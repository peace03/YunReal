"""Picture with alpha -> dense mesh, with the shape half of TRELLIS.2-4B on an 8 GB card.

usage: python -I generate.py <TRELLIS.2 checkout> <model cache> <out folder> [options json] <picture.png> [more pictures of the same head]
Model cache: a Hugging Face cache folder that already holds microsoft/TRELLIS.2-4B, the structure decoder of microsoft/TRELLIS-image-large
(both MIT) and facebook/dinov3-vitl16-pretrain-lvd1689m (DINOv3 License, accepted by the user; not for military use). Nothing is downloaded.
Only one network is on the card at a time, the others stay on the disk. More than one picture: every step follows the mean of the
pictures, weighted by "views". Writes mesh.npz (v: cube of edge 1, y towards the viewer's back; f) and report.json with times and peaks.
"""
import gc
import glob
import json
import os
import sys
import threading
import time

import numpy as np
import torch
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import shape_only  # noqa: E402

OPTIONS = {"resolution": 1024, "seed": 42, "tokens": 49152, "views": [1.0], "structure": {}, "shape": {}, "tile": 9000}


class Peaks:
    """Largest use of the card by this process and of memory, per stage."""

    def __init__(self):
        import psutil
        self.me, self.stage, self.table, self.start, self.go = psutil.Process(), None, {}, 0, True
        self.before = self.used()
        threading.Thread(target=self.watch, daemon=True).start()

    @staticmethod
    def used():
        free, total = torch.cuda.mem_get_info()
        return total - free

    def watch(self):
        while self.go:
            if self.stage:
                row = self.table[self.stage]
                row["card_mib"] = max(row["card_mib"], (self.used() - self.before) >> 20)
                row["ram_mib"] = max(row["ram_mib"], self.me.memory_info().rss >> 20)
            time.sleep(0.05)

    def __call__(self, name):
        torch.cuda.synchronize()
        if self.stage:
            row = self.table[self.stage]
            row["seconds"] = round(time.time() - self.start, 1)
            row["tensors_mib"] = torch.cuda.max_memory_allocated() >> 20
            print(self.stage, row, flush=True)
        gc.collect()
        torch.cuda.empty_cache()
        torch.cuda.reset_peak_memory_stats()
        self.start = time.time()
        if name:
            self.table[name] = {"card_mib": 0, "ram_mib": 0}
        self.stage = name


def cached(folder, repo, name):
    hits = glob.glob(f"{folder}/models--{repo.replace('/', '--')}/snapshots/*/{name}")
    assert hits, f"{repo}/{name} is not in the cache"
    return hits[0].replace("\\", "/")


def network(models, path):
    from safetensors.torch import load_file
    config = json.load(open(path + ".json"))
    quiet = {k: getattr(torch.nn.init, k) for k in ("xavier_uniform_", "normal_", "constant_", "kaiming_uniform_", "zeros_", "uniform_", "trunc_normal_")}
    for k in quiet:
        setattr(torch.nn.init, k, lambda t, *_, **__: t)
    try:
        net = getattr(models, config["name"])(**config["args"])
    finally:
        for k, f in quiet.items():
            setattr(torch.nn.init, k, f)
    missing, extra = net.load_state_dict(load_file(path + ".safetensors"), strict=False)
    made = {k for k, _ in net.named_buffers()}  # tables the constructor fills
    assert not set(missing) - made and not extra, (missing, extra)
    return net.eval().requires_grad_(False).cuda()


def features(path, pictures, sizes):
    from transformers import DINOv3ViTModel
    net = DINOv3ViTModel.from_pretrained(path, local_files_only=True).eval().cuda()
    mean, std = (torch.tensor(a).cuda()[:, None, None] for a in ((0.485, 0.456, 0.406), (0.229, 0.224, 0.225)))
    out = {}
    for s in sizes:
        out[s] = []
        for p in pictures:
            a = torch.tensor(np.asarray(p.resize((s, s), Image.LANCZOS)).astype("f4") / 255).cuda().permute(2, 0, 1)
            h = net.embeddings(((a - mean) / std)[None], bool_masked_pos=None)
            place = net.rope_embeddings(a[None])
            for layer in net.layer:
                h = layer(h, position_embeddings=place)
                h = h[0] if isinstance(h, tuple) else h
            out[s].append(torch.nn.functional.layer_norm(h, h.shape[-1:]))
    return out


def prepared(path):
    """The picture on black, cut to the square around its alpha (as the original pipeline does it)."""
    im = Image.open(path)
    assert im.mode == "RGBA", "the picture needs an alpha channel"
    a = np.asarray(im)[..., 3]
    y, x = np.nonzero(a > 0.8 * 255)
    side = max(np.ptp(x), np.ptp(y)) // 2
    cx, cy = (x.min() + x.max()) / 2, (y.min() + y.max()) / 2
    box = [int(cx - side), int(cy - side), int(cx + side), int(cy + side)]
    q = np.asarray(im.crop(box)).astype("f4") / 255
    return Image.fromarray((q[..., :3] * q[..., 3:] * 255).astype("u1")), box


class Together(torch.nn.Module):
    """One network that follows several pictures: the mean of its answers to each."""

    def __init__(self, net, weights):
        super().__init__()
        self.net, self.weights = net, [w / sum(weights) for w in weights]

    def forward(self, x, t, cond, **kw):
        if not isinstance(cond, list):
            return self.net(x, t, cond, **kw)
        out = None
        for w, c in zip(self.weights, cond):
            a = self.net(x, t, c, **kw) * w
            out = a if out is None else out + a
        return out


@torch.no_grad()
def main(source, cache, out, *rest):
    o = {**OPTIONS, **(json.loads(rest[0]) if rest[0].startswith("{") else {})}
    files = [r for r in rest if not r.startswith("{")]
    os.makedirs(out, exist_ok=True)
    models, sparse, samplers = shape_only.load(source)
    place = json.load(open(cached(cache, "microsoft/TRELLIS.2-4B", "pipeline.json")))["args"]
    norm = {k: torch.tensor(v).cuda()[None] for k, v in place["shape_slat_normalization"].items()}
    weights = lambda n: cached(cache, "microsoft/TRELLIS.2-4B", f"ckpts/{n}.safetensors")[:-12]  # noqa: E731
    peak = Peaks()
    begin = time.time()
    pictures, boxes = zip(*(prepared(f) for f in files))
    pictures[0].save(f"{out}/input.png")
    torch.manual_seed(o["seed"])
    report = {"options": o, "boxes": boxes}

    def sample(kind, net, noise, cond, extra):
        s = place[f"{kind}_sampler"]
        run = getattr(samplers, s["name"])(**s["args"])
        return run.sample(Together(net, o["views"]), noise, cond=cond, neg_cond=torch.zeros_like(cond[0]), **{**s["params"], **extra}, verbose=False).samples

    def latent(name, coords, cond):
        net = network(models, weights(name))
        x = sparse.SparseTensor(feats=torch.randn(len(coords), net.in_channels).cuda(), coords=coords)
        x = sample("shape_slat", net, x, cond, o["shape"])
        return x * norm["std"] + norm["mean"]
    try:
        peak("features")
        cond = features(os.path.dirname(cached(cache, "facebook/dinov3-vitl16-pretrain-lvd1689m", "config.json")), pictures, [512] + [1024] * (o["resolution"] > 512))
        peak("structure")
        net = network(models, weights("ss_flow_img_dit_1_3B_64_bf16"))
        z = sample("sparse_structure", net, torch.randn(1, net.in_channels, *[net.resolution] * 3).cuda(), cond[512], o["structure"])
        del net
        net = network(models, cached(cache, "microsoft/TRELLIS-image-large", "ckpts/ss_dec_conv3d_16l8_fp16.safetensors")[:-12])
        solid = torch.nn.functional.max_pool3d((net(z) > 0).float(), 2, 2) > 0.5
        coords = torch.argwhere(solid)[:, [0, 2, 3, 4]].int()
        del net, z
        report["structure_voxels_32"] = len(coords)
        peak("shape_512")
        x = latent("slat_flow_img2shape_dit_1_3B_512_bf16", coords, cond[512])
        size = o["resolution"]
        if size > 512:
            peak("finer_structure")
            net = network(models, weights("shape_dec_next_dc_f16c32_fp16"))
            fine = net.upsample(x, upsample_times=4)
            del net
            while True:
                coords = torch.cat([fine[:, :1], ((fine[:, 1:] + 0.5) / 512 * (size // 16)).int()], 1).unique(dim=0)
                if len(coords) < o["tokens"] or size == 1024:
                    break
                size -= 128
            report["structure_voxels_fine"] = len(coords)
            peak("shape_1024")
            x = latent("slat_flow_img2shape_dit_1_3B_1024_bf16", coords, cond[1024])
        report["resolution"] = size
        torch.save({"coords": x.coords.cpu(), "feats": x.feats.cpu(), "size": size, "report": {**report, "stages": dict(peak.table)}}, f"{out}/latent.pt")
        peak("mesh")
        net = network(models, weights("shape_dec_next_dc_f16c32_fp16"))
        net.set_resolution(size)
        v, f, report["decoder_tiles"] = shape_only.decode(net, x, size, o["tile"])
        report["vertices"], report["triangles"] = len(v), len(f)
        np.savez(f"{out}/mesh.npz", v=v.numpy().astype("f4"), f=f.numpy().astype("i4"), box=boxes[0])
        peak(None)
    except torch.OutOfMemoryError as e:
        report["out_of_memory"] = [peak.stage, str(e)[:300]]
    peak.go = False
    report["stages"], report["seconds"] = peak.table, round(time.time() - begin, 1)
    json.dump(report, open(f"{out}/report.json", "w"), indent=1)
    print(json.dumps(report))


if __name__ == "__main__":
    main(*sys.argv[1:])
