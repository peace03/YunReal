"""The faces of a generated mesh turned outwards.

usage: python -I oriented.py <mesh.npz> <out.npz>
TRELLIS.2 marks which edges of its grid the surface crosses, not in which direction, so a face points along its grid axis whether that is out
or in and the normals of neighbours cancel. The skin is one open sheet (nothing is modelled under the hair, the bust is cut), so a flood
from outside gets into the head and cannot tell the two sides apart. What can be seen can: every vertex sums the directions
from which it is visible and a face is turned to that side. Faces that nothing sees keep their direction.
Output: v, f, the unit normal n of every vertex and which faces something sees; the same axes as the mesh of generate.py.
"""
import sys
import time

import numpy as np
import torch
from scipy import ndimage

VIEWS, PIXELS, SLACK, SPREAD = 96, 720, 2.5 / 512, 4


def floor_points(v):
    """Points that close the cut of the bust, or the views from below would look into the head."""
    low = v[v[:, 2] < v[:, 2].min() + 2 / 512]
    plan = np.zeros((1024, 1024), bool)
    i = ((low[:, :2] + 0.5) * 1023).round().astype(int).clip(0, 1023)
    plan[i[:, 0], i[:, 1]] = True
    plan = ndimage.binary_fill_holes(ndimage.binary_closing(np.pad(plan, 60), iterations=40))[60:-60, 60:-60]
    at = np.argwhere(plan) / 1023 - 0.5
    return np.c_[at, np.full(len(at), v[:, 2].min())].astype("f4")


def seen_from(v, extra):
    """Sum of the directions towards the views that see every vertex; orthographic depth maps of the vertices themselves."""
    total = torch.zeros_like(v)
    k = torch.arange(VIEWS).cuda() + 0.5
    z, turn = 1 - 2 * k / VIEWS, k * np.pi * (3 - 5 ** 0.5)
    for d in torch.stack([torch.cos(turn) * (1 - z * z).sqrt(), torch.sin(turn) * (1 - z * z).sqrt(), z], 1):
        a = torch.linalg.cross(d, torch.eye(3).cuda()[d.abs().argmin()])
        a = a / a.norm()
        b = torch.linalg.cross(d, a)

        def place(p):
            i, j = (((p @ e / 1.75 + 0.5) * PIXELS).long().clamp(0, PIXELS - 1) for e in (a, b))
            return i * PIXELS + j, p @ d
        depth = torch.full((PIXELS * PIXELS,), -9.0).cuda()
        i, h = place(v)
        for at, high in ((i, h), place(extra)):
            depth.scatter_reduce_(0, at, high, "amax")
        depth = torch.nn.functional.max_pool2d(depth.view(1, 1, PIXELS, PIXELS), 3, 1, 1).view(-1)
        total += d * (h > depth[i] - SLACK)[:, None]
    return total


def main(path, out):
    begin = time.time()
    d = np.load(path)
    v, f = torch.tensor(d["v"]).cuda(), torch.tensor(d["f"].astype(np.int64))
    side = seen_from(v, torch.tensor(floor_points(d["v"])).cuda())
    shown = torch.cat([(side[t.cuda()].abs().amax(2) > 0).any(1).cpu() for t in f.split(3_000_000)])
    for _ in range(SPREAD):  # vertices hidden by their neighbours take the side of those
        more = side * 1.0
        for t in f.split(3_000_000):
            t = t.cuda()
            g = side[t].sum(1)
            for k in range(3):
                more.index_add_(0, t[:, k], g)
        side = torch.nn.functional.normalize(more, dim=1)
    n = torch.zeros_like(v)
    turned = blind = 0
    flip = []
    for t in f.split(3_000_000):
        t = t.cuda()
        p = v[t]
        m = torch.linalg.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
        g = (m * side[t].sum(1)).sum(1)
        m[g < 0] *= -1
        for k in range(3):
            n.index_add_(0, t[:, k], m)
        t[g < 0] = t[g < 0][:, [0, 2, 1]]
        flip.append(t.cpu())
        turned, blind = turned + int((g < 0).sum()), blind + int((g == 0).sum())
    print("%.0f %% of the faces turned, %.0f %% seen, %.0f %% without any side, %.1f s" % (
        100 * turned / len(f), 100 * shown.float().mean(), 100 * blind / len(f), time.time() - begin))
    np.savez(out, v=d["v"], f=torch.cat(flip).numpy().astype("i4"), seen=shown.numpy(), n=torch.nn.functional.normalize(n, dim=1).cpu().numpy())


if __name__ == "__main__":
    main(*sys.argv[1:])
