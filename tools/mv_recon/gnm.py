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


def nostril_ring(head, grow):
    """Vertices of the nostril pockets and of `grow` face rings around them."""
    q = head.skin_quads
    m = ~(head.skin_group("skin_exterior") | head.skin_group("eye_sockets") | head.skin_group("mouth_sock"))
    faces = m[q].all(1)
    for _ in range(grow):
        v = np.zeros(len(m), bool)
        v[q[faces]] = True
        faces = v[q].any(1)
    v = np.zeros(len(m), bool)
    v[q[faces]] = True
    return v


def nostril_canals(head, landmarks, directions=64):
    """How deep each skin vertex lies in a nostril (0 rim .. 1) and the way of the canals (m per unit).

    The nostrils of GNM are pockets of 5 to 8 mm whose lit back wall shows from the front. They are found on the mean head by the
    share of open sky, so the numbers belong to the topology; pushing them on along the canal lets shadows close them."""
    x, t = head.v[head.skin_ids] * 1e3, triangles(head.skin_quads)
    m = np.load(landmarks)
    mark = (head.v[m["ids"]] * m["bary"][..., None]).sum(1) * 1e3
    base = mark[[98, 97, 2, 326, 327, 1]].mean(0)
    n = np.zeros_like(x)
    e = np.cross(x[t[:, 1]] - x[t[:, 0]], x[t[:, 2]] - x[t[:, 0]])
    for k in range(3):
        np.add.at(n, t[:, k], e)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    near = np.nonzero(np.linalg.norm(x - base, axis=1) < 20)[0]
    t = t[np.linalg.norm(x[t].mean(1) - base, axis=1) < 32]
    k = np.arange(directions) + 0.5  # evenly spread over the sphere
    up, turn = 1 - 2 * k / directions, k * 2.399963
    sky = np.c_[np.sqrt(1 - up ** 2) * np.cos(turn), up, np.sqrt(1 - up ** 2) * np.sin(turn)]
    a = x[t[:, 0]]
    e1, e2, o = x[t[:, 1]] - a, x[t[:, 2]] - a, x[near] + 0.05 * n[near]
    s = o[:, None] - a[None]
    q = np.cross(s, e1[None])
    reach, full, free = (q * e2).sum(2), np.zeros(len(near)), np.zeros(len(near))
    for d in sky:
        h = np.cross(d, e2)
        det = (e1 * h).sum(1)
        inv = np.where(np.abs(det) > 1e-9, 1 / np.where(det == 0, 1, det), 0)
        u, v = (s * h).sum(2) * inv, (q @ d) * inv
        hit = ((u >= 0) & (v >= 0) & (u + v <= 1) & (reach * inv > 1e-2)).any(1)
        w = np.maximum(n[near] @ d, 0)
        full += w
        free += w * ~hit
    deep = np.zeros(len(x))
    deep[near] = np.clip((0.55 - free / full) / 0.30, 0, 1)
    deep[~nostril_ring(head, 0)] = 0  # the rim itself was fitted to the pictures and stays
    deep[np.abs(x[:, 0]) > 14] = 0  # the grooves beside the wings are no canals
    return deep * deep * (3 - 2 * deep), np.array([0.0, 0.009, -0.0045])


def on_lid_edge(head, ids, bary, which):
    """Rows (skin vertices, weights) of the landmarks `which` moved to the front edge of the lids. The detector puts them on the edge
    in a portrait, but about a millimetre beside it on a grey render without lashes, which is where the map comes from."""
    q, x = head.skin_quads, head.v[head.skin_ids]
    lining = head.skin_group("eye_sockets")
    touch = lining[q].all(1)
    v = np.zeros(len(x), bool)
    v[q[touch]] = True
    grown = v[q].any(1)
    e = np.sort(np.concatenate([q[grown][:, [0, 1]], q[grown][:, [1, 2]], q[grown][:, [2, 3]], q[grown][:, [3, 0]]]), 1)
    e, count = np.unique(e, axis=0, return_counts=True)
    e = e[count == 1]
    p = (head.v[ids[which]] * bary[which][..., None]).sum(1)
    flat = np.array([1, 1, 0.3])  # the way in depth counts less: the detector sees a picture
    a, b = x[e[:, 0]] * flat, x[e[:, 1]] * flat

    def nearest(p):
        at = p[:, None] * flat
        f = np.clip(((at - a) * (b - a)).sum(2) / np.maximum(((b - a) ** 2).sum(1), 1e-12), 0, 1)
        k = np.linalg.norm(at - (a + f[..., None] * (b - a)), axis=2).argmin(1)
        f = f[np.arange(len(p)), k]
        return k, f, x[e[k, 0]] * (1 - f)[:, None] + x[e[k, 1]] * f[:, None]

    _, _, to = nearest(p)
    lost = np.nonzero(np.linalg.norm(p - to, axis=1) > 0.008)[0]  # found somewhere else on the render: between its neighbours
    for i in lost:
        r = i // 16 * 16
        p[i] = (to[r + (i - 1) % 16] + to[r + (i + 1) % 16]) / 2
    k, f, to = nearest(p)
    print("lid landmarks moved to the edge, mm:", np.round(1e3 * np.linalg.norm(p - to, axis=1), 1).tolist(), "lost ones", lost.tolist())
    return np.stack([e[k, 0], e[k, 1], e[k, 1]], 1), np.stack([1 - f, f, 0 * f], 1)


def bust(head):
    """Offsets (m) that give the short bust of GNM shoulders under the shirt and take its cut edge out of the picture. No portrait
    measures these parts: the shirt covers them."""
    x, q = head.v[head.skin_ids], head.skin_quads
    s = np.clip((0.155 - x[:, 1]) / 0.09, 0, 1)
    wide = np.clip(s / 0.4, 0, 1)
    out = np.zeros_like(x)
    out[:, 0] = 0.5 * x[:, 0] * wide * wide * (3 - 2 * wide)
    out[:, 1] = -0.03 * s * s
    e = np.sort(np.concatenate([q[:, [0, 1]], q[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]]]), 1)
    e, count = np.unique(e, axis=0, return_counts=True)
    ring = np.zeros(len(x), bool)
    ring[e[count == 1]] = True
    ring &= x[:, 1] < 0.155
    done = np.zeros(len(x), bool)
    for down in (0.09, 0.05, 0.025, 0.010, 0.003):
        out[ring, 1] -= down
        done |= ring
        near = np.zeros(len(x), bool)
        near[e[ring[e].any(1)]] = True
        ring = near & ~done
    return out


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
