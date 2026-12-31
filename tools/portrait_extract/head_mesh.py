"""Shared pieces of the portrait extraction: the control mesh with its subdivision levels, a camera, a small rasteriser."""
from __future__ import annotations

import json
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "nobody_port"))
import cage  # noqa: E402

unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)  # noqa: E731


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


class Shape:
    """Folder written by export_shape.ts. Lengths in mm, x to the left of the person, y up, z to the front."""

    def __init__(self, folder):
        self.dir = Path(folder)
        self.info = json.loads((self.dir / "shape.json").read_text(encoding="utf-8"))
        self.names = self.info["names"]
        self.quads = [self.load(f"q{i}", np.uint32).reshape(-1, 4).astype(np.int64) for i in range(4)]
        self.count = [self.info["n0"]] + [int(q.max()) + 1 for q in self.quads[1:]]
        self.mirror = [self.load(f"mirror{i}", np.uint32).astype(np.int64) for i in range(4)]
        q, names, ids, part, sharp = cage.build_cage()
        assert names == self.names and np.array_equal(q, self.quads[0])
        self.levels = cage.levels(len(names), q, sharp)
        assert np.array_equal(self.levels[-1].fine_q, self.quads[3])
        self.template = self.load("template", np.float64).reshape(-1, 3)
        self.person = self.load("person", np.float64).reshape(-1, 3)
        self.uv = self.load("uv", np.float32).reshape(-1, 2)
        self.weld = self.load("weld", np.uint32).astype(np.int64)  # drawn vertex -> welded vertex
        self.region = self.load("region", np.uint8)
        self.drawn = self.load("triangles", np.uint32).reshape(-1, 3).astype(np.int64)
        self.tris = self.weld[self.drawn]
        self.part = np.array(self.info["parts"])[self.load("part", np.uint16)]  # part name per welded vertex of level 3
        first = np.full(self.count[3], -1)
        first[self.weld[::-1]] = np.arange(len(self.weld))[::-1]
        self.first = first  # welded -> first drawn copy

    def load(self, name, t):
        return np.fromfile(self.dir / f"{name}.bin", t)

    def carry(self, x, start, stop=3):
        for level in self.levels[start:stop]:
            x = level.carry(x)
        return x

    def restrict(self, x, level):
        """Values of level 3 at the vertices a coarser level already has."""
        return x[:self.count[level]]


def quad_normals(x, q):
    n = np.zeros_like(x)
    fn = np.cross(x[q[:, 2]] - x[q[:, 0]], x[q[:, 3]] - x[q[:, 1]])
    for k in range(q.shape[1]):
        np.add.at(n, q[:, k], fn)
    return unit(n)


def tri_normals(x, t):
    n = np.zeros_like(x)
    fn = np.cross(x[t[:, 1]] - x[t[:, 0]], x[t[:, 2]] - x[t[:, 0]])
    for k in range(3):
        np.add.at(n, t[:, k], fn)
    return unit(n)


class Camera:
    """Pin-hole: picture = f * (R x + t).xy / z + c, y down, looking along +z of the camera."""

    def __init__(self, R, t, f, c, size):
        self.R, self.t, self.f, self.c, self.size = np.asarray(R, float), np.asarray(t, float), float(f), np.asarray(c, float), tuple(size)

    @staticmethod
    def look(yaw, pitch, f, size, target=(0, -20, 40), distance=1500.0):
        a, b = np.radians([yaw, pitch])
        Y = np.array([[np.cos(a), 0, -np.sin(a)], [0, 1, 0], [np.sin(a), 0, np.cos(a)]])
        X = np.array([[1, 0, 0], [0, np.cos(b), -np.sin(b)], [0, np.sin(b), np.cos(b)]])
        R = np.diag([1.0, -1, -1]) @ X @ Y
        return Camera(R, np.array([0, 0, distance]) - R @ np.asarray(target, float), f, (size[0] / 2, size[1] / 2), size)

    def project(self, x):
        p = x @ self.R.T + self.t
        return p[:, :2] / p[:, 2:] * self.f + self.c, p[:, 2]

    @property
    def eye(self):
        return -self.R.T @ self.t

    def scaled(self, s):
        return Camera(self.R, self.t, self.f * s, self.c * s, (round(self.size[0] * s), round(self.size[1] * s)))

    def to_json(self):
        return dict(R=self.R.tolist(), t=self.t.tolist(), f=self.f, c=self.c.tolist(), size=list(self.size))

    @staticmethod
    def from_json(d):
        return Camera(d["R"], d["t"], d["f"], d["c"], d["size"])


def raster(uv, z, tris, size):
    """Nearest triangle per pixel (index, -1 outside) with its two first barycentric weights; only faces turned to the camera."""
    w, h = size
    q = uv[tris]
    a, b, c = q.transpose(1, 0, 2)
    area = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (b[:, 1] - a[:, 1]) * (c[:, 0] - a[:, 0])
    lo = np.ceil(q.min(1) - 0.5).astype(int)
    n = np.floor(q.max(1) - 0.5).astype(int) - lo + 1
    ok = (area < -1e-9) & (n > 0).all(1) & (lo < [w, h]).all(1) & (lo + n > 0).all(1)
    size_ = np.where(ok, n.max(1), 0)
    buf, hit, bary = np.zeros(w * h), np.full(w * h, -1), np.zeros((w * h, 2))
    last = 0
    for k in (1, 2, 3, 4, 6, 8, 12, 16, 24, 40, 80, 200):
        idx = np.nonzero((size_ > last) & (size_ <= k))[0]
        last = k
        for j in np.array_split(idx, max(1, len(idx) * k * k // 3000000)):
            if not len(j):
                continue
            x = lo[j, 0, None] + np.tile(np.arange(k), k)
            y = lo[j, 1, None] + np.repeat(np.arange(k), k)
            A, B, C = q[j].transpose(1, 0, 2)
            px, py = x + 0.5, y + 0.5
            u = ((B[:, 0, None] - px) * (C[:, 1, None] - py) - (B[:, 1, None] - py) * (C[:, 0, None] - px)) / area[j, None]
            v = ((C[:, 0, None] - px) * (A[:, 1, None] - py) - (C[:, 1, None] - py) * (A[:, 0, None] - px)) / area[j, None]
            inside = (u >= -1e-9) & (v >= -1e-9) & (u + v <= 1 + 1e-9) & (x >= 0) & (y >= 0) & (x < w) & (y < h)
            iz = 1 / z[tris[j]]
            d = u * iz[:, :1] + v * iz[:, 1:2] + (1 - u - v) * iz[:, 2:]
            f, s = np.nonzero(inside)
            p, dd = y[f, s] * w + x[f, s], d[f, s]
            order = np.argsort(dd, kind="stable")  # the nearest one is written last
            p, dd, f, s = p[order], dd[order], f[order], s[order]
            win = np.zeros(w * h, int) - 1
            win[p] = np.arange(len(p))
            r = win[win >= 0]
            r = r[dd[r] > buf[p[r]]]
            buf[p[r]], hit[p[r]] = dd[r], j[f[r]]
            bary[p[r]] = np.stack([u[f[r], s[r]], v[f[r], s[r]]], 1)
    return hit.reshape(h, w), np.concatenate([bary, 1 - bary.sum(1, keepdims=True)], 1).reshape(h, w, 3)


def clay(x, tris, cam, light=(0.35, 0.45, 0.8), values=None):
    """Quick grey picture of a mesh (float 0..1), or of per-vertex values."""
    uv, z = cam.project(x)
    hit, bary = raster(uv, z, tris, cam.size)
    t = tris[np.maximum(hit, 0)]
    if values is None:
        n = unit((tri_normals(x, tris)[t] * bary[..., None]).sum(2))
        view = unit(cam.eye - x.mean(0))
        side = unit(np.cross([0, 1, 0], view))
        up = np.cross(view, side)
        d = unit(light[0] * side + light[1] * up + light[2] * view)
        img = 0.12 + 0.75 * np.maximum(0, n @ d) + 0.1 * np.maximum(0, n @ unit(-side + 0.2 * view))
        img = np.repeat(img[..., None], 3, 2)
    else:
        img = (values[t] * bary[..., None]).sum(2)
    img[hit < 0] = 0.0
    return np.clip(img, 0, 1)
