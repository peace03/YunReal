"""pack:autorig — static mesh -> skeleton + skin weights with UniRig (offline authoring).

  <pack>/env/Scripts/python.exe packs/autorig/tools/autorig.py --mesh in.glb --out out/name \\
      [--license CC0-1.0 --author "..." --basis "..."]

Writes <out>.glb (skinned, any body shape), <out>.report.json and, for a humanoid in T / A pose,
<out>.source.json for the Character Conditioner (MCP tool `character.condition`).
The input is glTF / OBJ, Y up, facing +Z.

Upstream code that is GPL (the point-cloud encoder, Blender's bpy) is neither downloaded nor used:
the encoder is mesh_encoder.py, the pyrender voxelizer is replaced by `voxelize` below.
"""
from __future__ import annotations

import argparse
import json
import os
import struct
import sys
import tempfile
import time
import types

HERE = os.path.dirname(os.path.abspath(__file__))
SHARED = os.path.join(os.path.dirname(os.path.dirname(HERE)), "_shared")

# facebook/opt-350m: only its architecture is used (UniRig's checkpoint holds every weight), so the
# values come from here instead of a download at run time.
OPT_350M = dict(num_hidden_layers=24, num_attention_heads=16, ffn_dim=4096)


def default_pack_dir():
    root = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", tempfile.gettempdir()),
                                                            "YunReal", "models")
    return os.path.join(root, "unirig")


def _stub(name, **attrs):
    m = types.ModuleType(name)
    m.__dict__.update(attrs)
    sys.modules[name] = m
    return m


def install_shims(pack_dir):
    import torch.nn as nn
    import transformers  # noqa: F401 - probes for optional packages before the stubs below exist
    repo = os.path.join(pack_dir, "src", "UniRig")
    if not os.path.isdir(repo):
        raise SystemExit("pack:autorig is not installed: yunreal setup --packs autorig")
    sys.path[:0] = [HERE, SHARED, repo]  # SHARED: flash_attn on SDPA
    # Training framework: only base classes are referenced on the inference path.
    base = type("Base", (nn.Module,), {})
    hollow = type("Hollow", (), {"__init__": lambda self, *a, **k: None})
    cb = _stub("lightning.pytorch.callbacks", BasePredictionWriter=hollow, Callback=hollow)
    ut = _stub("lightning.pytorch.utilities", grad_norm=None)
    types_ = _stub("lightning.pytorch.utilities.types", TRAIN_DATALOADERS=object, EVAL_DATALOADERS=object)
    pl = _stub("lightning.pytorch", LightningModule=base, LightningDataModule=hollow, callbacks=cb, utilities=ut)
    ut.types = types_
    _stub("lightning", pytorch=pl, LightningModule=base, LightningDataModule=hollow)
    _stub("timm"), _stub("timm.models")
    _stub("timm.models.layers", DropPath=type("DropPath", (nn.Identity,), {"__init__": lambda s, *a: nn.Identity.__init__(s)}))
    # The GPL encoder folder is not on disk; this module takes its place.
    from mesh_encoder import PointPerceiverEncoder

    def encoder(**kw):
        kw.pop("flash", None)
        return PointPerceiverEncoder(**kw)

    _stub("src.model.michelangelo")
    _stub("src.model.michelangelo.get_model", get_encoder=encoder, get_encoder_simplified=encoder,
          AlignedShapeLatentPerceiver=type("Unused", (), {}), ShapeAsLatentPerceiverEncoder=PointPerceiverEncoder)
    return repo


def load_yaml(repo, rel):
    import yaml
    from box import Box
    with open(os.path.join(repo, rel), encoding="utf-8") as f:
        return Box(yaml.safe_load(f))


def build_model(repo, model_yaml, checkpoint, tokenizer=None, override=None):
    import torch
    from box import Box
    from src.model.parse import get_model
    cfg = load_yaml(repo, os.path.join("configs", "model", model_yaml))
    if override:
        override(cfg)
    if tokenizer is not None:
        cfg.tokenizer = tokenizer
    model = get_model(**cfg)
    torch.serialization.add_safe_globals([Box])
    state = torch.load(checkpoint, map_location="cpu", weights_only=True)["state_dict"]
    model.load_state_dict({k.removeprefix("model."): v for k, v in state.items()})
    return model.eval()


def voxelize(vertices, faces, grid=196, scale=1.0, backend=None):
    """Voxel centres inside the mesh (normalized [-1,1]): between the first and last surface voxel along
    at least two of the three axes. Stands in for upstream's pyrender depth-map test."""
    import numpy as np
    rng = np.random.default_rng(0)
    tri = vertices[faces]
    area = np.linalg.norm(np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), axis=1) / 2
    cell = 2.0 / grid
    n = int(min(4e6, max(2e5, area.sum() / cell ** 2 * 8)))
    pick = rng.choice(len(faces), n, p=area / area.sum())
    u, v = rng.random(n), rng.random(n)
    flip = u + v > 1
    u[flip], v[flip] = 1 - u[flip], 1 - v[flip]
    t = tri[pick]
    pts = np.concatenate([t[:, 0] + u[:, None] * (t[:, 1] - t[:, 0]) + v[:, None] * (t[:, 2] - t[:, 0]), vertices])
    ijk = np.clip(((pts + 1.0) / cell).astype(np.int64), 0, grid - 1)
    occ = np.zeros((grid,) * 3, bool)
    occ[tuple(ijk.T)] = True
    votes = np.zeros(occ.shape, np.int8)
    for axis in range(3):
        fwd = np.logical_or.accumulate(occ, axis=axis)
        back = np.flip(np.logical_or.accumulate(np.flip(occ, axis), axis=axis), axis)
        votes += fwd & back
    return (np.argwhere(votes >= 2).astype(np.float32) + 0.5) * cell - 1.0


def load_mesh(path):
    """-> welded (vertices Y up, faces)."""
    import numpy as np
    import trimesh
    m = trimesh.load(path, force="mesh", process=False)
    v, f = np.asarray(m.vertices, np.float64), np.asarray(m.faces, np.int64)
    if not len(f):
        raise SystemExit("the input has no triangles")
    ext = float(np.ptp(v, axis=0).max())
    _, first, inv = np.unique(np.round(v / (ext * 1e-6)).astype(np.int64), axis=0, return_index=True,
                              return_inverse=True)
    v, f = v[first], inv.ravel()[f]
    f = f[(f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]
    used = np.unique(f)
    remap = -np.ones(len(v), np.int64)
    remap[used] = np.arange(len(used))
    return v[used], remap[f]


def make_asset(v, f, joints=None, tails=None, parents=None, names=None):
    import numpy as np
    import trimesh
    from src.data.asset import Asset
    from src.data.raw_data import RawData
    m = trimesh.Trimesh(v, f, process=False)
    raw = RawData(vertices=v.astype(np.float32), vertex_normals=np.array(m.vertex_normals, np.float32), faces=f,
                  face_normals=np.array(m.face_normals, np.float32), joints=joints, tails=tails, skin=None,
                  no_skin=None, parents=parents, names=names, matrix_local=None)
    return Asset.from_raw_data(raw_data=raw, cls="articulationxl", path="", data_name="")


def transform(repo, asset, name):
    from src.data.transform import TransformConfig, transform_asset
    cfg = load_yaml(repo, os.path.join("configs", "transform", name))
    transform_asset(asset=asset, transform_config=TransformConfig.parse(config=cfg.predict_transform_config))
    return asset


def predict_skeleton(repo, pack_dir, v, f, seed):
    """-> (joints (J, 3), tails (J, 3), parents) in the input (Blender Z-up) frame."""
    import numpy as np
    import torch
    from src.model import unirig_ar
    from src.tokenizer.parse import get_tokenizer
    from src.tokenizer.spec import TokenizerConfig
    from transformers import OPTConfig

    class LocalConfig:
        @staticmethod
        def from_pretrained(pretrained_model_name_or_path, **kw):
            return OPTConfig(**OPT_350M, **kw)

    unirig_ar.AutoConfig = LocalConfig
    tok = get_tokenizer(config=TokenizerConfig.parse(
        config=load_yaml(repo, "configs/tokenizer/tokenizer_parts_articulationxl_256.yaml")))
    model = build_model(repo, "unirig_ar_350m_1024_81920_float32.yaml",
                        os.path.join(pack_dir, "skeleton", "articulation-xl_quantization_256", "model.ckpt"), tok,
                        lambda c: c.llm.update(_attn_implementation="sdpa")).cuda()
    np.random.seed(seed)
    torch.manual_seed(seed)
    a = make_asset(v, f)
    lo, hi = a.vertices.min(0), a.vertices.max(0)
    center, scale = (lo + hi) / 2, (hi - lo).max() / 2
    transform(repo, a, "inference_ar_transform.yaml")
    kwargs = dict(load_yaml(repo, "configs/system/ar_inference_articulationxl.yaml").generate_kwargs)
    cls = kwargs.pop("assign_cls")
    kwargs.pop("no_cls"), kwargs.pop("use_dir_cls")
    with torch.no_grad(), torch.autocast("cuda", dtype=torch.bfloat16):
        out = model.generate(vertices=torch.from_numpy(a.sampled_vertices.astype(np.float32)).cuda(),
                             normals=torch.from_numpy(a.sampled_normals.astype(np.float32)).cuda(), cls=cls, **kwargs)
    del model
    torch.cuda.empty_cache()
    return out.joints * scale + center, out.tails * scale + center, list(out.parents)


def predict_skin(repo, pack_dir, v, f, joints, tails, parents, seed):
    """-> weights (V, J)."""
    import numpy as np
    import torch
    from src.data import vertex_group
    from src.system.skin import reskin
    vertex_group.voxelization = voxelize
    model = build_model(repo, "unirig_skin.yaml", os.path.join(pack_dir, "skin", "articulation-xl", "model.ckpt")).cuda()
    np.random.seed(seed)
    torch.manual_seed(seed)
    J = len(joints)
    a = make_asset(v, f, joints.astype(np.float32), tails.astype(np.float32), parents, [f"bone_{i}" for i in range(J)])
    transform(repo, a, "inference_skin_transform.yaml")

    def t(x, dtype=np.float32):
        return torch.from_numpy(np.ascontiguousarray(x, dtype=dtype))[None].cuda()

    n = len(a.sampled_vertices)
    batch = {"num_bones": t(J, np.int64), "vertices": t(a.sampled_vertices), "normals": t(a.sampled_normals),
             "joints": t(a.joints), "tails": t(a.tails), "voxel_skin": t(a.sampled_vertex_groups["voxel_skin"]),
             "parents": t([-1 if p is None else p for p in a.parents], np.int64), "offset": torch.tensor([n]).cuda(), "path": [""]}
    with torch.no_grad(), torch.autocast("cuda", dtype=torch.bfloat16):
        skin = model.predict_step(batch)[0].float().cpu().numpy()
    del model
    torch.cuda.empty_cache()
    return reskin(sampled_vertices=a.sampled_vertices, vertices=a.vertices,
                  parents=[None if p is None or p < 0 else p for p in a.parents], faces=a.faces, sampled_skin=skin,
                  sample_method="median", alpha=2.0, threshold=0.03)


def top4(weights):
    import numpy as np
    order = np.argsort(-weights, axis=1)[:, :4]
    w = np.take_along_axis(weights, order, 1)
    w = np.where(w < 0.005, 0.0, w)
    empty = w.sum(1) <= 0
    w[empty, 0] = 1.0
    w /= w.sum(1, keepdims=True)
    if order.shape[1] < 4:
        pad = 4 - order.shape[1]
        order, w = np.pad(order, ((0, 0), (0, pad))), np.pad(w, ((0, 0), (0, pad)))
    return order.astype(np.uint16), w.astype(np.float32)


def write_skinned_glb(path, v, f, joints, parents, weights):
    """Minimal glTF 2.0: one skinned primitive, one translation-only node per bone."""
    import numpy as np
    import trimesh
    v = v.astype(np.float32)
    normals = np.array(trimesh.Trimesh(v, f, process=False).vertex_normals, np.float32)
    ids, w = top4(weights)
    ids = np.where(w > 0, ids, 0).astype(np.uint16)
    inverse = np.tile(np.eye(4, dtype=np.float32), (len(joints), 1, 1))
    inverse[:, 3, :3] = -joints  # column-major translation
    views, accessors, blob = [], [], bytearray()

    def add(array, component, kind, **extra):
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": array.nbytes})
        blob.extend(array.tobytes())
        blob.extend(b"\0" * (-len(blob) % 4))
        accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": len(array),
                          "type": kind, **extra})
        return len(accessors) - 1

    prim = {"attributes": {
        "POSITION": add(v, 5126, "VEC3", min=v.min(0).tolist(), max=v.max(0).tolist()),
        "NORMAL": add(normals, 5126, "VEC3"),
        "JOINTS_0": add(ids, 5123, "VEC4"),
        "WEIGHTS_0": add(w, 5126, "VEC4")},
        "indices": add(f.astype(np.uint32).reshape(-1), 5125, "SCALAR")}
    ibm = add(inverse.reshape(len(joints), 16), 5126, "MAT4")
    nodes = []
    for i, p in enumerate(parents):
        root = p is None or p < 0
        local = joints[i] - (0 if root else joints[p])
        kids = [k for k, q in enumerate(parents) if q == i]
        nodes.append({"name": f"bone_{i}", "translation": [float(x) for x in local],
                      **({"children": kids} if kids else {})})
    nodes.append({"name": "mesh", "mesh": 0, "skin": 0})
    roots = [i for i, p in enumerate(parents) if p is None or p < 0]
    doc = {"asset": {"version": "2.0", "generator": "YunReal pack:autorig"}, "scene": 0,
           "scenes": [{"nodes": [*roots, len(joints)]}], "nodes": nodes, "meshes": [{"primitives": [prim]}],
           "skins": [{"joints": list(range(len(joints))), "inverseBindMatrices": ibm}],
           "buffers": [{"byteLength": len(blob)}], "bufferViews": views, "accessors": accessors}
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    with open(path, "wb") as out:
        out.write(struct.pack("<III", 0x46546C67, 2, 28 + len(text) + len(blob)))
        out.write(struct.pack("<II", len(text), 0x4E4F534A) + text)
        out.write(struct.pack("<II", len(blob), 0x004E4942) + bytes(blob))


def source_json(name, v, f, joints, parents, weights, license_):
    """CharacterSource for `character.condition`; raises role_map.RoleError for non-humanoids."""
    from role_map import to_humanoid
    humanoid, w = to_humanoid(joints, parents, weights)
    influences = [[[int(j), round(float(x), 6)] for j, x in enumerate(row) if x >= 0.005] for row in w]
    return {"name": name, "unit_scale": 1.0, "up": "y", "forward": "+z", "license": license_, "files": [],
            "positions": v.round(6).tolist(), "triangles": f.tolist(), "joints": humanoid, "influences": influences}


def main(argv=None):
    ap = argparse.ArgumentParser(description="pack:autorig (offline authoring)")
    ap.add_argument("--mesh", required=True)
    ap.add_argument("--out", required=True, help="output base path, without extension")
    ap.add_argument("--pack-dir", default=None)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--license", default="", help="SPDX id of the INPUT mesh (needed for .source.json)")
    ap.add_argument("--author", default="")
    ap.add_argument("--basis", default="")
    ap.add_argument("--source-url", default="")
    a = ap.parse_args(argv)
    mesh_path, out = os.path.abspath(a.mesh), os.path.abspath(a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    pack_dir = a.pack_dir or default_pack_dir()
    os.environ["HF_HUB_OFFLINE"] = "1"

    import numpy as np
    import torch
    if not torch.cuda.is_available():
        raise SystemExit("pack:autorig needs an NVIDIA GPU")
    repo = install_shims(pack_dir)
    os.chdir(repo)  # upstream configs use repo-relative paths
    t0 = time.perf_counter()
    v, f = load_mesh(mesh_path)
    zup = np.stack([v[:, 0], -v[:, 2], v[:, 1]], 1)  # glTF Y up / +Z forward -> Blender Z up / -Y forward
    torch.cuda.reset_peak_memory_stats()
    joints, tails, parents = predict_skeleton(repo, pack_dir, zup, f, a.seed)
    t1 = time.perf_counter()
    skel_mib = torch.cuda.max_memory_reserved() / 2 ** 20
    torch.cuda.reset_peak_memory_stats()
    weights = predict_skin(repo, pack_dir, zup, f, joints, tails, parents, a.seed)
    t2 = time.perf_counter()

    def yup(p):
        return np.stack([p[:, 0], p[:, 2], -p[:, 1]], 1).astype(np.float32)

    j = yup(joints)
    write_skinned_glb(out + ".glb", v, f, j, parents, weights)
    report = {"mesh": os.path.basename(mesh_path), "seed": a.seed, "vertices": len(v), "triangles": len(f),
              "joints": len(j), "parents": [-1 if p is None else int(p) for p in parents],
              "joint_positions": j.round(4).tolist(),
              "skeleton_seconds": round(t1 - t0, 1), "skin_seconds": round(t2 - t1, 1),
              "skeleton_peak_reserved_mib": round(skel_mib),
              "skin_peak_reserved_mib": round(torch.cuda.max_memory_reserved() / 2 ** 20)}
    license_ = {"spdx": a.license, "author": a.author, "source_url": a.source_url, "title": os.path.basename(out),
                "basis": a.basis}
    try:
        from role_map import RoleError
        doc = source_json(os.path.basename(out), v, f, j, parents, weights, license_)
        with open(out + ".source.json", "w", encoding="utf-8") as fp:
            json.dump(doc, fp, separators=(",", ":"))
        report["humanoid"] = True
    except RoleError as e:
        report["humanoid"], report["humanoid_error"] = False, str(e)
    with open(out + ".report.json", "w", encoding="utf-8") as fp:
        json.dump(report, fp, indent=1)
    print(json.dumps({k: report[k] for k in report if k not in ("parents", "joint_positions")}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
