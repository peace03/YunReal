"""pack:mesh-gen — image (RGBA cut-out) -> textured glTF with TRELLIS image-large, offline.

Only the mesh path runs: DINOv2 -> sparse structure flow -> structured latent flow -> FlexiCubes
mesh decoder. One model is on the GPU at a time and the CUDA allocator is capped, so a run that does
not fit in VRAM fails instead of silently paging into system memory (Windows WDDM).
Upstream's GLB export (nvdiffrast / Gaussian splatting bake: research-only licences) is replaced by
fast-simplification + xatlas + a CPU bake of the decoder's vertex colours. The result has a base
colour texture and constant roughness / metallic: TRELLIS 1 does not predict PBR maps.

  <pack>/env/Scripts/python.exe packs/mesh_gen/tools/image_to_3d.py --image in.png --out out/thing.glb
"""
from __future__ import annotations

import argparse
import importlib
import json
import os
import sys
import tempfile
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
SHARED = os.path.join(os.path.dirname(os.path.dirname(HERE)), "_shared")


def default_pack_dir():
    root = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", tempfile.gettempdir()),
                                                            "YunReal", "models")
    return os.path.join(root, "trellis-image-large")


class EasyDict(dict):
    """Stand-in for `easydict` (LGPL): attribute access on a dict, which is all TRELLIS uses."""

    def __getattr__(self, k):
        try:
            return self[k]
        except KeyError as e:
            raise AttributeError(k) from e

    __setattr__ = dict.__setitem__


def _package(name, path):
    """Register a namespace for a subpackage without running its __init__ (which imports renderers)."""
    m = types.ModuleType(name)
    m.__path__ = [path]
    sys.modules[name] = m
    return m


def install_shims(pack_dir):
    src = os.path.join(pack_dir, "src")
    trellis = os.path.join(src, "TRELLIS", "trellis")
    if not os.path.isdir(trellis):
        raise SystemExit("pack:mesh-gen is not installed: yunreal setup --packs mesh-gen")
    os.environ.update(ATTN_BACKEND="sdpa", SPARSE_ATTN_BACKEND="flash_attn", SPARSE_BACKEND="spconv",
                      SPCONV_ALGO="native", HF_HUB_OFFLINE="1", XFORMERS_DISABLED="1")
    sys.path.insert(0, SHARED)  # flash_attn on SDPA
    ed = types.ModuleType("easydict")
    ed.EasyDict = EasyDict
    sys.modules["easydict"] = ed
    for name in ("kaolin", "kaolin.utils", "kaolin.utils.testing"):
        sys.modules[name] = types.ModuleType(name)
    sys.modules["kaolin.utils.testing"].check_tensor = lambda *a, **k: True
    _package("trellis", trellis)
    _package("trellis.pipelines", os.path.join(trellis, "pipelines"))
    _package("trellis.representations", os.path.join(trellis, "representations"))
    mesh = _package("trellis.representations.mesh", os.path.join(trellis, "representations", "mesh"))
    _package("trellis.representations.mesh.flexicubes", os.path.join(src, "FlexiCubes"))
    # The decoders import the Gaussian / radiance-field types at module scope; they are never built.
    reps = sys.modules["trellis.representations"]
    reps.Strivec = reps.Gaussian = None
    for name, attr in (("radiance_field", "Strivec"), ("gaussian", "Gaussian"), ("octree", "DfsOctree")):
        m = types.ModuleType(f"trellis.representations.{name}")
        setattr(m, attr, None)
        sys.modules[m.__name__] = m
    cube = importlib.import_module("trellis.representations.mesh.cube2mesh")

    class CpuExtract(cube.SparseFeatures2Mesh):
        """FlexiCubes on the CPU: its dense 256^3 grid does not fit next to the decoder in 8 GB."""

        def __init__(self, device="cpu", res=64, use_color=True):
            super().__init__("cpu", res, use_color)

        def __call__(self, feats, training=False):
            sp = importlib.import_module("trellis.modules.sparse")
            cpu = sp.SparseTensor(coords=feats.coords.cpu(), feats=feats.feats.float().cpu())
            return super().__call__(cpu, training)

    mesh.SparseFeatures2Mesh, mesh.MeshExtractResult = CpuExtract, cube.MeshExtractResult
    reps.MeshExtractResult = cube.MeshExtractResult


def prepare_image(path, white_bg=False):
    """Upstream preprocess for an image that already has alpha: square crop (1.2x), 518 px, premultiplied."""
    import numpy as np
    from PIL import Image
    im = Image.open(path)
    if white_bg and (im.mode != "RGBA" or np.asarray(im)[..., 3].min() == 255):
        rgb = np.asarray(im.convert("RGB"), np.int16)
        alpha = (np.abs(rgb - rgb[0, 0]).sum(-1) > 24).astype(np.uint8) * 255
        im = Image.fromarray(np.dstack([rgb.astype(np.uint8), alpha]), "RGBA")
    if im.mode != "RGBA" or np.asarray(im)[..., 3].min() == 255:
        raise SystemExit("the input needs a transparent background (RGBA); --white-bg keys out a flat background")
    ys, xs = np.nonzero(np.asarray(im)[..., 3] > 204)
    if not len(xs):
        raise SystemExit("the input has no opaque pixels")
    cx, cy = (xs.min() + xs.max()) / 2, (ys.min() + ys.max()) / 2
    size = int(max(xs.max() - xs.min(), ys.max() - ys.min()) * 1.2)
    im = im.crop((int(cx - size // 2), int(cy - size // 2), int(cx + size // 2), int(cy + size // 2)))
    a = np.asarray(im.resize((518, 518), Image.Resampling.LANCZOS), np.float32) / 255
    return a[..., :3] * a[..., 3:4]


class Gpu:
    """Runs one model at a time on the GPU and records the peak allocation of each stage."""

    def __init__(self, torch, cap_mib):
        self.torch, self.stages = torch, []
        total = torch.cuda.get_device_properties(0).total_memory / 2 ** 20
        self.total_mib = total
        torch.cuda.set_per_process_memory_fraction(min(1.0, cap_mib / total))

    def run(self, name, models, fn):
        t = self.torch
        t.cuda.empty_cache()
        t.cuda.reset_peak_memory_stats()
        t0 = time.perf_counter()
        for m in models:
            m.cuda()
        try:
            return fn()
        finally:
            self.stages.append({"stage": name, "seconds": round(time.perf_counter() - t0, 2),
                                "peak_allocated_mib": round(t.cuda.max_memory_allocated() / 2 ** 20),
                                "peak_reserved_mib": round(t.cuda.max_memory_reserved() / 2 ** 20)})
            print("  stage", self.stages[-1], flush=True)
            for m in models:
                m.cpu()


def load_pipeline(pack_dir):
    import torch
    from safetensors.torch import load_file
    install_shims(pack_dir)
    models = importlib.import_module("trellis.models")
    samplers = importlib.import_module("trellis.pipelines.samplers")
    with open(os.path.join(pack_dir, "pipeline.json"), encoding="utf-8") as f:
        args = json.load(f)["args"]
    nets = {}
    for key in ("sparse_structure_flow_model", "sparse_structure_decoder", "slat_flow_model", "slat_decoder_mesh"):
        stem = os.path.join(pack_dir, *args["models"][key].split("/"))
        with open(stem + ".json", encoding="utf-8") as f:
            cfg = json.load(f)
        net = models.__getattr__(cfg["name"])(**cfg["args"])
        net.load_state_dict(load_file(stem + ".safetensors"))
        nets[key] = net.eval()
    # Not torch.hub.load: hubconf.py imports the non-commercial Cell-DINO / X-Ray DINO backbones.
    sys.path.append(os.path.join(pack_dir, "src", "dinov2"))
    backbones = importlib.import_module("dinov2.hub.backbones")
    dino = getattr(backbones, args["image_cond_model"])(pretrained=False)
    weights = os.path.join(pack_dir, "dinov2", f"{args['image_cond_model'].replace('_reg', '')}_reg4_pretrain.pth")
    dino.load_state_dict(torch.load(weights, map_location="cpu", weights_only=True))
    nets["image_cond_model"] = dino.eval()
    ss = getattr(samplers, args["sparse_structure_sampler"]["name"])(**args["sparse_structure_sampler"]["args"])
    slat = getattr(samplers, args["slat_sampler"]["name"])(**args["slat_sampler"]["args"])
    return args, nets, ss, slat


def generate(pack_dir, image, seed, steps, cap_mib, report):
    """-> (vertices (N, 3), faces (F, 3), colours (N, 3)) as numpy, Y up."""
    import numpy as np
    import torch
    import torch.nn.functional as F
    if not torch.cuda.is_available():
        raise SystemExit("pack:mesh-gen needs an NVIDIA GPU")
    args, nets, ss_sampler, slat_sampler = load_pipeline(pack_dir)
    sp = importlib.import_module("trellis.modules.sparse")
    gpu = Gpu(torch, cap_mib)
    report["vram_total_mib"], report["vram_cap_mib"] = round(gpu.total_mib), cap_mib
    report["stages"] = gpu.stages
    mean = torch.tensor([0.485, 0.456, 0.406]).view(1, 3, 1, 1)
    std = torch.tensor([0.229, 0.224, 0.225]).view(1, 3, 1, 1)
    x = (torch.from_numpy(image).permute(2, 0, 1)[None] - mean) / std
    with torch.no_grad():
        def cond_fn():
            feats = nets["image_cond_model"](x.cuda(), is_training=True)["x_prenorm"]
            return F.layer_norm(feats, feats.shape[-1:])

        cond = gpu.run("image_cond", [nets["image_cond_model"]], cond_fn)
        neg = torch.zeros_like(cond)
        torch.manual_seed(seed)
        flow = nets["sparse_structure_flow_model"]
        params = {**args["sparse_structure_sampler"]["params"], **({"steps": steps} if steps else {})}

        def structure_fn():
            r = flow.resolution
            noise = torch.randn(1, flow.in_channels, r, r, r).cuda()
            return ss_sampler.sample(flow, noise, cond=cond, neg_cond=neg, **params, verbose=False).samples

        z = gpu.run("sparse_structure_flow", [flow], structure_fn)
        coords = gpu.run("sparse_structure_decoder", [nets["sparse_structure_decoder"]],
                         lambda: torch.argwhere(nets["sparse_structure_decoder"](z) > 0)[:, [0, 2, 3, 4]].int())
        report["active_voxels"] = int(coords.shape[0])
        flow = nets["slat_flow_model"]
        params = {**args["slat_sampler"]["params"], **({"steps": steps} if steps else {})}

        def latent_fn():
            noise = sp.SparseTensor(feats=torch.randn(coords.shape[0], flow.in_channels).cuda(), coords=coords)
            slat = slat_sampler.sample(flow, noise, cond=cond, neg_cond=neg, **params, verbose=False).samples
            norm = args["slat_normalization"]
            return slat * torch.tensor(norm["std"])[None].cuda() + torch.tensor(norm["mean"])[None].cuda()

        slat = gpu.run("slat_flow", [flow], latent_fn)

        def mesh_fn():
            dec = nets["slat_decoder_mesh"]
            m = dec(slat)[0]
            return (m.vertices.float().cpu().numpy(), m.faces.cpu().numpy(),
                    m.vertex_attrs[:, :3].float().cpu().numpy())

        v, f, c = gpu.run("mesh_decoder", [nets["slat_decoder_mesh"]], mesh_fn)
    if not len(f):
        raise SystemExit("TRELLIS returned an empty mesh")
    v = v @ np.array([[1, 0, 0], [0, 0, -1], [0, 1, 0]], np.float32)  # Z up -> Y up, as upstream to_glb
    return v, f.astype(np.int64), np.clip(c, 0, 1)


def clean_and_decimate(v, f, triangles, min_component=0.02):
    import fast_simplification
    import numpy as np
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    key, first, inv = np.unique(np.round(v / 1e-5).astype(np.int64), axis=0, return_index=True, return_inverse=True)
    v, f = v[first], inv.ravel()[f]
    f = f[(f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]
    adj = coo_matrix((np.ones(len(f) * 2), (np.r_[f[:, 0], f[:, 1]], np.r_[f[:, 1], f[:, 2]])), (len(v), len(v)))
    _, label = connected_components(adj, directed=False)
    size = np.bincount(label[f[:, 0]], minlength=label.max() + 1)
    f = f[size[label[f[:, 0]]] >= min_component * len(f)]
    used = np.unique(f)
    remap = -np.ones(len(v), np.int64)
    remap[used] = np.arange(len(used))
    v, f = v[used], remap[f]
    if len(f) > triangles:
        v, f = fast_simplification.simplify(v.astype(np.float32), f.astype(np.int32),
                                            target_reduction=1.0 - triangles / len(f))
    return np.asarray(v, np.float32), np.asarray(f, np.int64)


def bake(v, f, hi_v, hi_c, size):
    """xatlas unwrap + nearest-surface-vertex colour bake. Returns (vertices, faces, uvs, RGB image)."""
    import numpy as np
    import xatlas
    from scipy.ndimage import distance_transform_edt
    from scipy.spatial import cKDTree
    atlas = xatlas.Atlas()
    atlas.add_mesh(v, f.astype(np.uint32))
    opts = xatlas.PackOptions()
    opts.resolution, opts.padding = size, 4
    atlas.generate(pack_options=opts)
    vmap, faces, uvs = atlas[0]
    v, faces = v[vmap], faces.astype(np.int64)
    tree = cKDTree(hi_v)
    img = np.zeros((size, size, 3), np.float32)
    done = np.zeros((size, size), bool)
    px = uvs * [size - 1, size - 1]
    for tri in faces:
        p = px[tri]
        lo, hi = np.floor(p.min(0)).astype(int), np.ceil(p.max(0)).astype(int)
        area = (p[1, 0] - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * (p[1, 1] - p[0, 1])
        if abs(area) < 1e-9:
            continue
        xs, ys = np.meshgrid(np.arange(lo[0], hi[0] + 1), np.arange(lo[1], hi[1] + 1))
        w1 = ((xs - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * (ys - p[0, 1])) / area
        w2 = ((p[1, 0] - p[0, 0]) * (ys - p[0, 1]) - (xs - p[0, 0]) * (p[1, 1] - p[0, 1])) / area
        w0 = 1 - w1 - w2
        m = (w0 >= -0.02) & (w1 >= -0.02) & (w2 >= -0.02)
        if not m.any():
            continue
        pos = w0[m, None] * v[tri[0]] + w1[m, None] * v[tri[1]] + w2[m, None] * v[tri[2]]
        d, i = tree.query(pos, 4)
        w = 1.0 / (d + 1e-6)
        img[ys[m], xs[m]] = (hi_c[i] * w[..., None]).sum(1) / w.sum(1, keepdims=True)
        done[ys[m], xs[m]] = True
    near = distance_transform_edt(~done, return_distances=False, return_indices=True)
    img = img[near[0], near[1]]
    return v, faces, uvs, (np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8)


def write_glb(path, v, f, uvs, texture):
    import numpy as np
    import trimesh
    from PIL import Image
    # xatlas UVs have v = row / height; trimesh flips v on glTF export.
    uv = np.column_stack([uvs[:, 0], 1.0 - uvs[:, 1]])
    mat = trimesh.visual.material.PBRMaterial(baseColorTexture=Image.fromarray(texture), metallicFactor=0.0,
                                              roughnessFactor=0.8)
    mesh = trimesh.Trimesh(v, f, process=False, visual=trimesh.visual.TextureVisuals(uv=uv, material=mat))
    mesh.vertex_normals  # noqa: B018 - compute so the exporter writes NORMAL
    with open(path, "wb") as out:
        out.write(trimesh.exchange.gltf.export_glb(trimesh.Scene(mesh), include_normals=True))


def main(argv=None):
    ap = argparse.ArgumentParser(description="pack:mesh-gen (offline authoring)")
    ap.add_argument("--image", required=True, help="RGBA cut-out .png")
    ap.add_argument("--out", required=True, help="output .glb")
    ap.add_argument("--pack-dir", default=None)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--steps", type=int, default=0, help="sampler steps (0 = pipeline.json, 25)")
    ap.add_argument("--triangles", type=int, default=30000)
    ap.add_argument("--texture-size", type=int, default=1024)
    ap.add_argument("--vram-cap-mib", type=int, default=7400, help="hard cap of the CUDA allocator")
    ap.add_argument("--white-bg", action="store_true", help="key out a flat background colour")
    a = ap.parse_args(argv)
    pack_dir = a.pack_dir or default_pack_dir()
    report = {"image": os.path.basename(a.image), "seed": a.seed, "status": "failed"}
    out = os.path.abspath(a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    t0 = time.perf_counter()
    code = 1
    try:
        image = prepare_image(a.image, a.white_bg)
        v, f, c = generate(pack_dir, image, a.seed, a.steps, a.vram_cap_mib, report)
        report["raw_vertices"], report["raw_triangles"] = len(v), len(f)
        lv, lf = clean_and_decimate(v, f, a.triangles)
        lv, lf, uvs, tex = bake(lv, lf, v, c, a.texture_size)
        write_glb(out, lv, lf, uvs, tex)
        report.update(status="succeeded", vertices=len(lv), triangles=len(lf))
        code = 0
    except RuntimeError as e:  # torch.cuda.OutOfMemoryError is a RuntimeError
        report["error"] = str(e).split("\n")[0][:300]
        print(report["error"], file=sys.stderr)
    report["seconds"] = round(time.perf_counter() - t0, 1)
    with open(out + ".report.json", "w", encoding="utf-8") as fp:
        json.dump(report, fp, indent=1)
    print(json.dumps(report))
    return code


if __name__ == "__main__":
    sys.exit(main())
