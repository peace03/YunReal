"""GNM Head v4 (Google, Apache-2.0) for the reconstruction: skin mesh, identity and expression basis, landmark places."""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "nobody_port"))
import cage  # noqa: E402

FACE_PARTS = ("skin", "teeth", "gums", "tongue", "eyes")


class Head:
    """Vertices in metres, x to the left of the person, y up, z to the front. Skin vertices come first."""

    def __init__(self, path):
        z = np.load(path)
        self.v = z["template_vertex_positions"].astype(np.float64)
        self.identity = z["vertex_identity_basis"]
        self.expression = z["expression_basis"]
        self.expression_names = [str(n) for n in z["expression_names"]]
        self.quads = z["quads"].astype(np.int64)
        self.mirror = z["mirror_indices"].astype(np.int64)
        self.groups = {str(n): z["vertex_groups"][i] > 0.5 for i, n in enumerate(z["vertex_group_names"])}
        self.quad_uvs = z["quad_uvs"]
        skin = self.groups["skin"]
        self.skin_ids = np.nonzero(skin)[0]
        self.to_skin = np.full(len(self.v), -1)
        self.to_skin[self.skin_ids] = np.arange(len(self.skin_ids))
        self.skin_quads = self.to_skin[self.quads[skin[self.quads].all(1)]]

    def skin_group(self, name):
        return self.groups[name][self.skin_ids]

    def levels(self, count):
        """Catmull-Clark operators over the skin quads (no creases)."""
        return cage.levels(len(self.skin_ids), self.skin_quads, {}, count)


def triangles(quads):
    return np.concatenate([quads[:, [0, 1, 2]], quads[:, [0, 2, 3]]])


def carry_matrix(level):
    """Sparse matrix of one subdivision step (scipy csr)."""
    from scipy import sparse
    n = level.n
    # The step is linear, so its columns follow from the stencils; build them from the level's own tables.
    q, a, b, s = level.q, level.a, level.b, level.s
    m, f = level.m, level.F
    rows, cols, vals = [], [], []

    def add(r, c, v):
        rows.append(np.asarray(r).reshape(-1)); cols.append(np.asarray(c).reshape(-1))
        vals.append(np.broadcast_to(v, np.shape(r)).reshape(-1).astype(np.float64))
    face = np.repeat(np.arange(f)[:, None], 4, 1)
    add(n + m + face, q, 0.25)
    t = np.minimum(1, s)
    e = np.arange(m)
    for v in (a, b):
        add(n + e, v, 0.375 + 0.125 * t)
        add(n + e, v, np.where(t < 1, -(1 - t) / 8, 0))
    for g in (level.f0, level.f1):
        ok = (g >= 0) & (t < 1)
        r = np.repeat((n + e[ok])[:, None], 4, 1)
        add(r, q[g[ok]], np.repeat(((1 - t[ok]) / 16)[:, None], 4, 1))
    k = (np.bincount(a, minlength=n) + np.bincount(b, minlength=n)).astype(float)
    w = (s > 0).astype(float)
    sn = np.bincount(a, w, minlength=n) + np.bincount(b, w, minlength=n)
    ss = np.bincount(a, s, minlength=n) + np.bincount(b, s, minlength=n)
    r = np.where(sn >= 2, np.minimum(1, ss / np.maximum(sn, 1)), 0)
    two = sn == 2
    v = np.arange(n)
    add(v, v, (1 - r) * (1 - 7 / (4 * k)) + r * np.where(two, 0.75, 1.0))
    for x, y in ((a, b), (b, a)):
        add(x, y, (1 - r[x]) * 1.5 / k[x] ** 2 + r[x] * np.where(two[x], 0.125 * w, 0))
    add(q, np.roll(q, -2, 1), (1 - r[q]) * 0.25 / k[q] ** 2)
    return sparse.csr_matrix((np.concatenate(vals), (np.concatenate(rows), np.concatenate(cols))), shape=(level.fine_n, n))
