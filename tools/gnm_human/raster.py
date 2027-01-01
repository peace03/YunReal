"""Triangle rasteriser in plain PyTorch: hard visibility, differentiable barycentrics. No third-party renderer is used.

The gradient of the picture inside a surface flows through the barycentrics (`interpolate`); the gradient of the outline
comes from `outline_vertices` and the distance fields of losses.py, because a hard z-buffer has none at its edges.
"""
from __future__ import annotations

import os

import torch

GPU = torch.cuda.is_available() and not os.environ.get("MV_CPU")
if not torch.cuda.is_available():  # the tools that only draw pictures work without a graphics card too
    torch.Tensor.cuda = lambda self, *_, **__: self
SIZES = (2, 4, 8, 16, 32, 64, 128, 256, 512)


def rasterize(xy, z, tris, height, width, chunk=6_000_000):
    """Nearest triangle per pixel: (H, W) long, -1 where empty. xy: (V, 2) px with pixel centres at +0.5, z > 0."""
    with torch.no_grad():
        p = xy[tris]  # T, 3, 2
        d = z[tris]
        low = torch.ceil(p.amin(1) - 0.5).long()
        high = torch.floor(p.amax(1) - 0.5).long()
        low = torch.maximum(low, torch.zeros_like(low))
        high = torch.minimum(high, torch.tensor([width - 1, height - 1], device=xy.device))
        span = (high - low + 1).amax(1)
        area = (p[:, 1, 0] - p[:, 0, 0]) * (p[:, 2, 1] - p[:, 0, 1]) - (p[:, 1, 1] - p[:, 0, 1]) * (p[:, 2, 0] - p[:, 0, 0])
        live = ((high >= low).all(1)) & (area.abs() > 1e-9) & (d.amin(1) > 0)
        best = torch.full((height * width,), 2 ** 62, dtype=torch.int64, device=xy.device)
        near, far = d[live].min(), d[live].max()
        scale = (2 ** 30 - 1) / (far - near).clamp_min(1e-9)
        before = 0
        for size in SIZES:
            pick = torch.nonzero(live & (span > before) & (span <= size)).squeeze(1)
            before = size
            if not len(pick):
                continue
            gy, gx = torch.meshgrid(torch.arange(size, device=xy.device), torch.arange(size, device=xy.device), indexing="ij")
            grid = torch.stack([gx.reshape(-1), gy.reshape(-1)], 1)
            step = max(1, chunk // (size * size))
            for s in range(0, len(pick), step):
                t = pick[s:s + step]
                cell = low[t][:, None] + grid[None]
                ok = (cell <= high[t][:, None]).all(2)
                b = barycentric(cell + 0.5, p[t][:, None])
                ok &= (b >= -1e-6).all(2)
                inv = (b / d[t][:, None]).sum(2).clamp_min(1e-12)
                key = (((1 / inv - near) * scale).clamp(0, 2 ** 30).long() << 31) | t[:, None]
                place = cell[..., 1] * width + cell[..., 0]
                best.scatter_reduce_(0, place[ok], key[ok], "amin")
        return torch.where(best == 2 ** 62, -1, best & (2 ** 31 - 1)).reshape(height, width)


def barycentric(q, p):
    """Screen-space barycentrics of points q (..., 2) in triangles p (..., 3, 2)."""
    a, b, c = p[..., 0, :], p[..., 1, :], p[..., 2, :]
    cross = lambda u, v: u[..., 0] * v[..., 1] - u[..., 1] * v[..., 0]  # noqa: E731
    area = cross(b - a, c - a)
    area = torch.where(area.abs() < 1e-12, torch.full_like(area, 1e-12), area)
    u = cross(b - q, c - q) / area
    v = cross(c - q, a - q) / area
    return torch.stack([u, v, 1 - u - v], -1)


def pixels(hit, xy, z, tris):
    """Covered pixels as (row, column), their triangle and perspective-correct barycentrics (differentiable)."""
    where = torch.nonzero(hit >= 0)
    tri = tris[hit[where[:, 0], where[:, 1]]]
    q = where.flip(1).to(xy.dtype) + 0.5
    b = barycentric(q, xy[tri])
    b = b / z[tri]
    return where, tri, b / b.sum(1, keepdim=True)


def interpolate(values, tri, bary):
    return (values[tri] * bary[..., None]).sum(1)


def vertex_normals(x, tris):
    e = torch.linalg.cross(x[tris[:, 1]] - x[tris[:, 0]], x[tris[:, 2]] - x[tris[:, 0]])
    n = torch.zeros_like(x)
    for k in range(3):
        n = n.index_add(0, tris[:, k], e)
    return torch.nn.functional.normalize(n, dim=1, eps=1e-20)


def edges_of(tris):
    """Unique edges with their two faces (-1 on an open border): (E, 2), (E, 2)."""
    e = torch.cat([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
    f = torch.arange(len(tris), device=tris.device).repeat(3)
    e = e.sort(1).values
    key = e[:, 0] * (2 ** 31) + e[:, 1]
    order = key.argsort(stable=True)
    key, f, e = key[order], f[order], e[order]
    first = torch.ones_like(key, dtype=torch.bool)
    first[1:] = key[1:] != key[:-1]
    start = torch.nonzero(first).squeeze(1)
    second = torch.full_like(start, -1)
    has = start + 1 < len(key)
    same = has.clone()
    same[has] = ~first[start[has] + 1]
    second[same] = f[start[same] + 1]
    return e[start], torch.stack([f[start], second], 1)


def outline_points(xy, z, tris, edges, faces, hit, depth_gap=0.004, margin=1.6):
    """Midpoints of the edges that form the outline of the picture: one side faces the camera, the other does not, and
    the background is next to it. Returns indices into `edges`."""
    with torch.no_grad():
        p = xy[tris]
        front = ((p[:, 1, 0] - p[:, 0, 0]) * (p[:, 2, 1] - p[:, 0, 1]) - (p[:, 1, 1] - p[:, 0, 1]) * (p[:, 2, 0] - p[:, 0, 0])) < 0
        a = front[faces[:, 0]]
        b = torch.where(faces[:, 1] >= 0, front[faces[:, 1].clamp_min(0)], ~a)
        rim = torch.nonzero(a != b).squeeze(1)
        mid = xy[edges[rim]].mean(1)
        h, w = hit.shape
        empty = (hit < 0).float()[None, None]
        near = torch.nn.functional.max_pool2d(empty, 5, 1, 2)[0, 0] > 0
        ij = (mid - 0.5).round().long()
        inside = (ij[:, 0] >= 2) & (ij[:, 0] < w - 2) & (ij[:, 1] >= 2) & (ij[:, 1] < h - 2)
        ij = ij.clamp_min(0)
        keep = inside & near[ij[:, 1].clamp_max(h - 1), ij[:, 0].clamp_max(w - 1)]
        return rim[keep]
