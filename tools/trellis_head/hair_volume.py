"""Volumes for long_hair.py: a grid over the head with its solids, distances and the hairs crossed on the way out. Lengths in mm."""
from __future__ import annotations

import numpy as np
from scipy import ndimage


class Grid:
    """Cubes of `cell` mm over a box, with trilinear reading."""

    def __init__(self, low, high, cell):
        self.low, self.cell = low - 4 * cell, cell
        self.shape = tuple(np.ceil((high - self.low) / cell).astype(int) + 4)

    def at(self, p):
        return (p - self.low) / self.cell - 0.5

    def read(self, field, p, order=1):
        return ndimage.map_coordinates(field, self.at(p).T, order=order, mode="nearest", prefilter=False)

    def shell(self, x, tri=None):
        """Cells a surface runs through; its triangles are smaller than a cell or nearly so, without `tri` much smaller."""
        on = np.zeros(self.shape, bool)
        p = x[tri] if tri is not None else None
        for q in (p[:, 0], p[:, 1], p[:, 2], p.mean(1), (p[:, 0] + p[:, 1]) / 2, (p[:, 1] + p[:, 2]) / 2, (p[:, 2] + p[:, 0]) / 2) if tri is not None else (x,):
            i = np.round(self.at(q)).astype(int)
            on[tuple(i[((i >= 0) & (i < self.shape)).all(1)].T)] = True
        return on

    def solid(self, x, tri=None):
        """Everything the outside cannot reach. Small holes of the surface are closed first."""
        wall = ndimage.binary_dilation(self.shell(x, tri), iterations=2)
        lab, _ = ndimage.label(~wall)
        inside = ~(lab == lab[0, -1, 0])
        return ndimage.binary_erosion(inside, iterations=2, border_value=1)


def distance(solid, cell, soften):
    """Signed distance in mm, negative inside, smoothed."""
    d = ndimage.distance_transform_edt(~solid) - ndimage.distance_transform_edt(solid)
    return ndimage.gaussian_filter((d * cell).astype("f4"), soften)


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def flat(v, n):
    return unit(v - (v * n).sum(-1, keepdims=True) * n)


def words16(a):
    return np.ascontiguousarray(a).view(np.uint32).reshape(-1)


def octahedral(n):
    p = n / np.abs(n).sum(1, keepdims=True)
    q = np.where(p[:, 2:] >= 0, p[:, :2], (1 - np.abs(p[:, 1::-1])) * np.where(p[:, :2] >= 0, 1, -1))
    return words16(np.round(q * 32767).astype(np.int16))


class Frame:
    """Renderer frame (mm) <-> the frame of the cameras (m, GNM)."""

    def __init__(self, uv):
        self.scale, self.turn, self.move = float(uv["scale"]), uv["turn"], uv["move"]

    def into(self, x):
        return 1e3 * self.scale * x @ self.turn.T + self.move

    def back(self, p):
        return (p - self.move) @ self.turn / (1e3 * self.scale)


def six(dense, cell_m):
    """Integral of a density from every cell to the edge of the box, towards +x -x +y -y +z -z."""
    out = []
    for a in range(3):
        c = np.cumsum(dense, a) * cell_m
        total = np.take(c, [-1], a)
        out += [total - c + 0.5 * dense * cell_m, c - 0.5 * dense * cell_m]
    return out


def blocked(solid, axis, positive):
    f = np.flip(solid, axis) if positive else solid
    b = np.maximum.accumulate(f, axis)
    return np.flip(b, axis) if positive else b


def splat(grid, points, radius):
    """Cross section of hairs per volume (1/m), from lines of points in mm (lines, points, 3) with radius in um each."""
    a, b = points[:, :-1].reshape(-1, 3), points[:, 1:].reshape(-1, 3)
    long = np.linalg.norm(b - a, axis=1)
    area = 2e-3 * np.repeat(radius, points.shape[1] - 1) * long * np.pi / 4  # mm2, mean over directions
    dense = np.zeros(grid.shape)
    parts = 6
    for k in range(parts):
        c = grid.at(a + (b - a) * (k + 0.5) / parts)
        i = np.floor(c).astype(int)
        f = c - i
        for corner in np.ndindex(2, 2, 2):
            j = np.clip(i + corner, 0, np.array(grid.shape) - 1)
            np.add.at(dense, tuple(j.T), area / parts * np.prod(np.where(np.array(corner), f, 1 - f), 1))
    return dense / grid.cell ** 3 * 1e3


def skin_square(model, uv_file, refined):
    from pack_gnm import Target
    from skin_stats import Square
    t = Target(model, uv_file)
    q = Square(t, t.place(refined["x"].astype(float)))
    return q.place, q.on


def veil(grid, crossed, body, place, on):
    """Share of the light that reaches every texel of the skin through the hair, per direction, and of the room's light."""
    normal = unit(np.stack([grid.read(f, place[on]) for f in body], 1))
    size = len(place)
    p = place[on] + 2.5 * normal
    n = np.stack([grid.read(ndimage.gaussian_filter(c, 0.8), p) for c in crossed], 1)
    inside = ((grid.at(p) > 0) & (grid.at(p) < np.array(grid.shape) - 1)).all(1)
    t = np.where(inside[:, None], np.exp(-n) + (1 - np.exp(-n)) * 0.5 ** n, 1)
    w = np.stack([np.maximum(normal[:, a] * s, 0) for a in range(3) for s in (1, -1)], 1)
    room = (t * w).sum(1) / np.maximum(w.sum(1), 1e-6)
    out = np.full((2, size, size, 4), 255, np.uint8)
    byte = np.round(255 * np.c_[t, room, np.ones(len(t))]).astype(np.uint8)
    out[0][on], out[1][on] = byte[:, :4], byte[:, 4:]
    far = ndimage.distance_transform_edt(~on, return_indices=True)[1]
    return out[:, far[0], far[1]]
