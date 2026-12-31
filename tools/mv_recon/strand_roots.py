"""Keeps the way strands grow when their roots move to another surface.

The renderer builds the first piece of a strand from the triangle of its root (`transform_strands` in hair.slang): a direction as
weights of two triangle edges, the angle against the surface normal, and a curvature in the frame of both. Those numbers mean
something else on every triangle. `grown` turns them into plain vectors, `planted` finds the numbers of another triangle."""
from __future__ import annotations

import numpy as np

HAIR, BROW, LASHES = 0, 2, (3, 4)


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


def cross_normals(x, t, weld=None):
    """Area-weighted vertex normals; vertices that share a place (`weld`) share the normal."""
    f = np.cross(x[t[:, 1]] - x[t[:, 0]], x[t[:, 2]] - x[t[:, 0]])
    at = t if weld is None else weld[t]
    n = np.stack([np.bincount(at.reshape(-1), np.repeat(f[:, k], 3), minlength=len(x)) for k in range(3)], 1)
    n = unit(n)
    return n if weld is None else n[weld]


def halves(a):
    return np.ascontiguousarray(a).view(np.float16).astype(float).reshape(len(a), -1)


def to_halves(a):
    return np.ascontiguousarray(a.astype(np.float16)).view(np.uint16).reshape(len(a), -1)


class Roots:
    """Frames at places (triangle, weights b and c) of a surface in mm."""

    def __init__(self, x, normal, t, tri, w):
        c = t[tri]
        b = np.c_[1 - w.sum(1), w][..., None]
        self.e1, self.e2 = x[c[:, 1]] - x[c[:, 0]], x[c[:, 2]] - x[c[:, 0]]
        self.n = unit((normal[c] * b).sum(1))
        self.place = (x[c] * b).sum(1)
        self.side = np.sqrt(np.linalg.norm(np.cross(self.e1, self.e2), axis=1))

    def bent_down(self, kind, spacing):
        """The part of the angle that `transform_strands` adds for the size of the triangle."""
        s = np.where(np.isin(kind, LASHES), 0.0, 0.436)
        return s * np.clip(1 - self.side / np.where(np.abs(spacing) < 1e-6, 1e-6, spacing), -0.3, 0.5)


def flat(v, n):
    return unit(v - (v * n).sum(1, keepdims=True) * n)


def grown(roots, kind, direction, angle, curve, spacing):
    """Direction on the surface, start direction and curvature vector of every strand."""
    y = direction.view(np.int16).astype(float) / 32767
    h = flat(y[:, :1] * roots.e1 + y[:, 1:] * roots.e2, roots.n)
    te = (angle[:, 0] + roots.bent_down(kind, spacing))[:, None]
    start = np.cos(te) * h + np.sin(te) * roots.n
    up = -np.sin(te) * h + np.cos(te) * roots.n
    first = np.where((kind == BROW) & (curve[:, 0] > 0), -curve[:, 0], curve[:, 0])
    return h, start, first[:, None] * up + curve[:, 1:] * np.cross(roots.n, h), te[:, 0]


def planted(roots, kind, h, start, bend, te, angle, curve, spacing):
    """The columns (direction, angle, curve) on new roots. Lashes keep their direction in space, whatever the edge of the lid does
    there; hair and eyebrows keep their angle against the skin."""
    lash = np.isin(kind, LASHES)[:, None]
    n = roots.n
    side = flat(np.where(lash, start, h), n)
    want = np.where(lash[:, 0], np.arcsin(np.clip((start * n).sum(1), -1, 1)), te)
    angle, curve = angle.copy(), curve.copy()
    angle[:, 0] = want - roots.bent_down(kind, spacing)
    up = -np.sin(want)[:, None] * side + np.cos(want)[:, None] * n
    turned = np.stack([(bend * up).sum(1), (bend * np.cross(n, side)).sum(1)], 1)
    curve = np.where(lash, turned, curve)
    # `side` as weights of the edges: it lies in the plane of the normal, the edges in that of the triangle.
    a, b = roots.e1 - (roots.e1 * n).sum(1, keepdims=True) * n, roots.e2 - (roots.e2 * n).sum(1, keepdims=True) * n
    m = np.cross(a, b)
    area = (m * n).sum(1)
    area = np.where(np.abs(area) < 1e-12, 1e-12, area)
    y = np.stack([(np.cross(side, b) * n).sum(1) / area, (np.cross(a, side) * n).sum(1) / area], 1)
    y /= np.maximum(np.abs(y).max(1, keepdims=True), 1e-12)
    return np.round(y * 32767).astype(np.int16).view(np.uint16), to_halves(angle), to_halves(curve)


def moved(p, old, new):
    """Strand columns of a person file `p` for the frames `new`, read with the frames `old`."""
    kind = p["strand_kind"][:, 0] & 255
    angle, curve, spacing = halves(p["strand_angle"]), halves(p["strand_curve"]), halves(p["strand_area"])[:, 0]
    d, a, c = planted(new, kind, *grown(old, kind, p["strand_direction"], angle, curve, spacing), angle, curve, spacing)
    return {"strand_direction": d, "strand_angle": a, "strand_curve": c}
