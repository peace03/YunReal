"""Clay and normal pictures of a reconstruction next to its inputs.  python -I clay.py <refined .npz> <views folder> <views.json> <out .png> [x0,y0,x1,y1 as shares per view ...]"""
import json
import os
import sys

import numpy as np
import torch
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import raster  # noqa: E402 (first: it sends everything to the processor if MV_CPU is set)
import cameras  # noqa: E402


def shade(x, t, cam, box, height, width, eyes=None):
    """box: x0, y0, x1, y1 in shares of the picture. Returns clay, normals (camera axes), covered."""
    x = torch.tensor(x, dtype=torch.float32).cuda()
    t = torch.tensor(t).cuda()
    c = torch.tensor(cam, dtype=torch.float32).cuda()
    r = cameras.FLIP.float() @ cameras.rotation(c[:3])
    n = raster.vertex_normals(x, t) @ r.T
    p = x @ r.T + c[3:6]
    k = height / (box[3] - box[1])
    f = 3.54 * k * torch.exp(c[6])
    xy = torch.stack([f * p[:, 0] / p[:, 2] + k / 2 - box[0] * k, f * p[:, 1] / p[:, 2] + k / 2 - box[1] * k], 1)
    hit = raster.rasterize(xy, p[:, 2], t, height, width)
    w, v, b = raster.pixels(hit, xy, p[:, 2], t)
    m = torch.nn.functional.normalize(raster.interpolate(n, v, b), dim=1) * torch.tensor([1.0, -1, -1]).cuda()
    q = raster.interpolate(p, v, b)
    if eyes is not None:  # plain spheres
        for e in torch.tensor(eyes, dtype=torch.float32).cuda():
            o = r @ e[:3] + c[3:6]
            y, u = torch.meshgrid(torch.arange(height).cuda() + 0.5, torch.arange(width).cuda() + 0.5, indexing="ij")
            d = torch.stack([(u + box[0] * k - k / 2) / f, (y + box[1] * k - k / 2) / f, torch.ones_like(u)], -1)
            d = torch.nn.functional.normalize(d, dim=-1)
            h = (d @ o)
            s = h * h - (o @ o) + e[3] ** 2
            z = torch.full((height, width), 9.0).cuda()
            z[w[:, 0], w[:, 1]] = q[:, 2]
            g = h - torch.sqrt(s.clamp_min(0))
            at = (s > 0) & (d[..., 2] * g < z)
            here = at[w[:, 0], w[:, 1]]
            sn = torch.nn.functional.normalize(d * g[..., None] - o, dim=-1) * torch.tensor([1.0, -1, -1]).cuda()
            m[here] = sn[w[:, 0], w[:, 1]][here]
    light = torch.nn.functional.normalize(torch.tensor([0.45, 0.45, 0.75]), dim=0).cuda()
    fill = torch.nn.functional.normalize(torch.tensor([-0.7, 0.1, 0.5]), dim=0).cuda()
    clay, normal = torch.full((height, width, 3), 0.18).cuda(), torch.zeros((height, width, 3)).cuda()
    clay[w[:, 0], w[:, 1]] = (0.08 + 0.75 * (m @ light).clamp(0, 1) + 0.2 * (m @ fill).clamp(0, 1))[:, None] * torch.tensor([1.0, 0.93, 0.88]).cuda()
    normal[w[:, 0], w[:, 1]] = m * 0.5 + 0.5
    return clay.clamp(0, 1).cpu().numpy() ** (1 / 1.8), normal.cpu().numpy(), (hit >= 0).cpu().numpy()


def main(path, folder, config, out, *boxes):
    d = np.load(path)
    data = {v["name"]: v for v in json.load(open(config, encoding="utf-8"))["views"]}
    rows = []
    for i, name in enumerate(d["names"]):
        name = str(name)
        box = [float(q) for q in boxes[i].split(",")] if i < len(boxes) else [0.15, 0.0, 0.85, 0.7]
        h, w = 640, round(640 * (box[2] - box[0]) / (box[3] - box[1]))
        im = Image.open(data[name]["image"]).convert("RGB")
        a = np.asarray(im.resize((w, h), Image.LANCZOS, box=[box[0] * im.width, box[1] * im.height, box[2] * im.width, box[3] * im.height])) / 255
        n = np.load(f"{folder}/{name}.npz")["normal"].astype("f4")
        s = n.shape[0]
        ri = np.clip((box[1] + (np.arange(h) + 0.5) / h * (box[3] - box[1])) * s, 0, s - 1).astype(int)
        ci = np.clip((box[0] + (np.arange(w) + 0.5) / w * (box[2] - box[0])) * s, 0, n.shape[1] - 1).astype(int)
        clay0 = shade(d["plain"], d["tris"], d["cams"][i], box, h, w, d["eyes"])[0]
        clay, normal, _ = shade(d["x"], d["tris"], d["cams"][i], box, h, w, d["eyes"])
        rows.append(np.concatenate([a, n[ri][:, ci] * 0.5 + 0.5, normal, clay0, clay], 1))
    width = max(r.shape[1] for r in rows)
    rows = [np.pad(r, ((0, 0), (0, width - r.shape[1]), (0, 0))) for r in rows]
    Image.fromarray((np.concatenate(rows) * 255).astype("u1")).save(out)


if __name__ == "__main__":
    main(*sys.argv[1:])
