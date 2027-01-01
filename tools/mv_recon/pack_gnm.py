"""Writes a head with GNM geometry for the portrait renderer: the shared pool of that topology and one person.

usage: python -I pack_gnm.py pool <gnm_head.npz> <uv .npz> <refined .npz> <human_pool.yhpool> <out .yhpool> [--skin <cells .npz>]
       python -I pack_gnm.py person <gnm_head.npz> <uv .npz> <refined .npz> <human_pool.yhpool> <source.yhuman> <gnm pool> <out .yhuman>
                                    [--eyes <eye parts .npz>] [--skin <skin tables .npz>] [--hair <eyebrows .npz>]
                                    [--settings <lid fold .npz>] [--name <text>]
Everything Nobody keeps per vertex, triangle or strand root is carried over through the texture coordinate: skin zones, lid
coordinates, roots and directions of hair and fuzz. Maps and strokes live in texture space already and are copied.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import gnm  # noqa: E402
import yhuman  # noqa: E402
import yrnb  # noqa: E402
import strand_roots  # noqa: E402
from nobody_head import Nobody  # noqa: E402

LEVELS = 2
FUZZ = 0.15  # fuzz per area against the source, which has as much as a grown man; the portraits show none (a design value)
LINING = ["goz/I1", "goz/I2", "agiz/i3", "agiz/ic", "agiz/g1", "agiz/g2", "agiz/g3", "agiz/g4", "agiz/b1", "agiz/b2"]


class Chart:
    """Finds the triangle of a texture layout below a texture coordinate."""

    def __init__(self, uv, tri):
        self.uv, self.tri = uv, tri
        p = uv[tri]
        self.a, self.e, self.f = p[:, 0], p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]
        self.det = self.e[:, 0] * self.f[:, 1] - self.e[:, 1] * self.f[:, 0]
        self.good = self.det > 1e-12
        if not self.good.any():
            raise ValueError("the UV chart has no positively wound, nondegenerate triangles")
        self.tree = cKDTree(p[self.good].mean(1))
        self.rows = np.nonzero(self.good)[0]

    def __call__(self, q):
        """Triangle and weights (b, c) for every row of q; the nearest one with clamped weights where nothing covers it."""
        tri, w, miss = np.full(len(q), -1), np.zeros((len(q), 2)), np.full(len(q), np.inf)
        left = np.arange(len(q))
        for k in dict.fromkeys(min(k, len(self.rows)) for k in (12, 60, 400)):
            _, near = self.tree.query(q[left], k=k, workers=-1)
            if k == 1:
                near = near[:, None]
            t = self.rows[near]
            d = q[left][:, None] - self.a[t]
            b = (d[..., 0] * self.f[t][..., 1] - d[..., 1] * self.f[t][..., 0]) / self.det[t]
            c = (self.e[t][..., 0] * d[..., 1] - self.e[t][..., 1] * d[..., 0]) / self.det[t]
            out = np.maximum(np.maximum(-b, -c), b + c - 1)
            j = out.argmin(1)
            r = np.arange(len(left))
            better = out[r, j] < miss[left]
            i = left[better]
            tri[i], miss[i] = t[r, j][better], out[r, j][better]
            w[i] = np.stack([b[r, j], c[r, j]], 1)[better]
            left = left[miss[left] > 1e-6]
            if not len(left):
                break
        w = np.clip(w, 0, 1)
        w /= np.maximum(w.sum(1, keepdims=True), 1)
        return tri, w, miss

    def carry_direction(self, tri, d, other, to):
        """Edge weights of a direction in triangle `tri` of this chart, as edge weights in triangle `to` of another."""
        v = d[:, :1] * self.e[tri] + d[:, 1:2] * self.f[tri]
        o = np.stack([v[:, 0] * other.f[to][:, 1] - v[:, 1] * other.f[to][:, 0], other.e[to][:, 0] * v[:, 1] - other.e[to][:, 1] * v[:, 0]], 1) / other.det[to][:, None]
        return o / np.maximum(np.abs(o).max(1, keepdims=True), 1e-12)


class Target:
    """The subdivided GNM skin with its layout."""

    def __init__(self, model, uv_file):
        self.head = gnm.Head(model)
        d = np.load(uv_file)
        self.frame = (float(d["scale"]), d["turn"], d["move"])
        self.uv0, self.uv_quads0, self.weld0 = np.round(np.clip(d["uv"], 0, 1) * 65535).astype(np.uint16), d["uv_quads"], d["weld"]
        self.quads0 = self.head.skin_quads
        self.shape = self.head.levels(LEVELS)
        self.chart = gnm.cage.levels(len(self.uv0), self.uv_quads0, {}, LEVELS)
        uv = self.uv0.astype(float) / 65535
        for level in self.chart:
            uv = level.carry(uv)
        self.uv = uv
        self.quads, self.uv_quads = self.shape[-1].fine_q, self.chart[-1].fine_q
        self.weld = np.zeros(len(uv), int)
        self.weld[self.uv_quads.reshape(-1)] = self.quads.reshape(-1)
        self.first = np.full(self.shape[-1].fine_n, -1)
        self.first[self.weld[::-1]] = np.arange(len(self.weld))[::-1]

    def place(self, x):
        """Refined head (m) in the frame of the renderer (m)."""
        k, r, t = self.frame
        return k * x @ r.T + t / 1e3

    def set_diagonals(self, bits):
        self.triangles = gnm.cage.triangles(self.uv_quads, bits)


def split_faces(target):
    """Coarser triangles for shadows and rays: one subdivision step in the face and at the ears, the control mesh elsewhere,
    without gaps between the two (coarse faces take in the edge points of finer neighbours)."""
    head, q, level = target.head, target.uv_quads0, target.chart[0]
    fine = np.any([head.skin_group(g)[target.quads0].any(1) for g in ("hockey_mask", "ears")], 0)
    n = level.n
    edge = {(int(a), int(b)): n + i for i, (a, b) in enumerate(zip(level.a, level.b))}
    split = set()
    for f in q[fine]:
        split.update((min(a, b), max(a, b)) for a, b in zip(f.tolist(), np.roll(f, -1).tolist()))
    out = [gnm.triangles(level.fine_q.reshape(-1, 4, 4)[fine].reshape(-1, 4))]
    assert np.array_equal(np.sort(level.fine_q.reshape(-1, 4, 4).min(2).min(1)[:5]), np.sort(q.min(1)[:5])), "children follow their parent"
    rest = []
    for f in q[~fine].tolist():
        loop = []
        for a, b in zip(f, f[1:] + f[:1]):
            loop.append(a)
            key = (min(a, b), max(a, b))
            if key in split:
                loop.append(edge[key])
        # Start at a point that is no edge point's end, so that the fan has no flat triangle.
        start = next((i for i, v in enumerate(loop) if v < n and loop[(i + 1) % len(loop)] < n and loop[i - 1] < n), None)
        if start is None:
            start = next((i for i, v in enumerate(loop) if v >= n), 0)
        loop = loop[start:] + loop[:start]
        rest += [[loop[0], loop[i], loop[i + 1]] for i in range(1, len(loop) - 1)]
    out.append(np.array(rest))
    return np.concatenate(out)


def write_pool(a):
    t = Target(a.model, a.uv)
    x = t.place(np.load(a.refined)["x"].astype(float))
    p = x[t.quads]
    bits = np.linalg.norm(p[:, 0] - p[:, 2], axis=1) <= np.linalg.norm(p[:, 1] - p[:, 3], axis=1)
    old, w = yhuman.Container(a.nobody), yhuman.Writer()
    tables = {
        "cage_quads": t.quads0.astype(np.uint16), "cage_uv_quads": t.uv_quads0.astype(np.uint16), "cage_uvs": t.uv0,
        "cage_creases": np.array([[0, 0, 0]], np.uint16), "quad_diagonals": np.packbits(bits, bitorder="little"),
        "proxy_triangles": split_faces(t).astype(np.uint32), "cage_levels": np.array([LEVELS], np.uint32),
    }
    h = hashlib.sha256()
    for name, v in tables.items():
        w.put(name, v, "topology")
        h.update(v.tobytes())
    for name in ("eye_ball_triangles", "eye_mesh_indices"):
        w.copy(old, name, "topology")
        h.update(old.blob(name))
    for name in yhuman.OPTICS:
        w.copy(old, name, "optics")
    mean = t.head.v[t.head.skin_ids] * float(np.load(a.refined)["scale"])
    w.put("base_cage", t.place(mean).astype(np.float32), "topology")
    if a.skin:
        w.put("cell_fields", np.load(a.skin)["cell_fields"], "cells", "paeth")
    else:
        w.copy(old, "cell_fields", "cells")
    w.copy(old, "cell_tiles", "cells")
    print("proxy triangles", len(tables["proxy_triangles"]), "drawn", 2 * len(t.quads))
    w.write(Path(a.out), yhuman.POOL_MAGIC, {"version": 1, "pool": h.hexdigest()[:16]})


def lid_tables(t, src, old, x):
    """Eyelid patch: every drawn triangle near a lid cut into 4, rounded by its normals, with the lid coordinates of Nobody."""
    tri_n = len(t.triangles)
    # Lid coordinates (column, mm from the edge, curve number) of the Nobody vertices that have them.
    table = src.person["lid_patch_coarse"]
    m = np.full(len(src.uv), -1)
    cs = np.zeros((len(src.uv), 2))
    # Rows: drawn vertex, two half floats, number of the curve.
    m[table[:, 0]] = table[:, 2]
    cs[table[:, 0]] = table[:, 1:2].copy().view(np.float16).reshape(-1, 2)
    tri, w, miss = old(t.uv)
    corners = src.triangles[tri]
    mm = m[corners]
    same = (mm[:, 0] >= 0) & (mm == mm[:, :1]).all(1) & (miss < 0.05)
    b = np.c_[1 - w.sum(1), w]
    c_new = (cs[corners] * b[..., None]).sum(1)
    m_new = np.where(same, mm[:, 0], -1)
    rows = np.nonzero(m_new >= 0)[0]
    half = lambda v: np.ascontiguousarray(v.astype(np.float16)).view(np.uint32).reshape(-1)  # noqa: E731
    coarse = np.stack([rows.astype(np.uint32), half(c_new[rows]), m_new[rows].astype(np.uint32), np.zeros(len(rows), np.uint32)], 1)
    # Which triangles the patch replaces: all corners on one of the four lid curves, up to 9 mm from the edge.
    k = m_new[t.triangles]
    c3 = c_new[t.triangles]
    pick = (k[:, 0] >= 0) & (k[:, 0] < 4) & (k == k[:, :1]).all(1) & (c3[..., 1].max(1) < 9) & (c3[..., 0].min(1) > 1) & (c3[..., 0].max(1) < 71)
    rows = np.nonzero(pick)[0]
    welded = t.weld[t.triangles]
    e = np.sort(np.concatenate([welded[rows][:, [0, 1]], welded[rows][:, [1, 2]], welded[rows][:, [2, 0]]]), 1)
    u, count = np.unique(e, axis=0, return_counts=True)
    rim = np.zeros(t.shape[-1].fine_n, bool)
    rim[u[count == 1]] = True
    rim_edge = {(int(a), int(b)) for a, b in u[count == 1]}
    N = 2  # 4 costs 7.7 MiB more per person and looks the same
    grid = [(i, j) for j in range(N + 1) for i in range(N + 1 - j)]
    number = {g: i for i, g in enumerate(grid)}
    small = []
    for j in range(N):
        for i in range(N - j):
            small.append([number[i, j], number[i + 1, j], number[i, j + 1]])
            if i + j < N - 1:
                small.append([number[i + 1, j], number[i + 1, j + 1], number[i, j + 1]])
    g = np.array(grid) / N
    bary = np.c_[1 - g.sum(1), g]
    free = (~rim[welded[rows]]).astype(float)
    # Zero on the border: bubble weights from the corners, and zero along border edges.
    weight = np.minimum(1, 2 * free @ bary.T)
    for a, b_, o in ((0, 1, 2), (1, 2, 0), (2, 0, 1)):
        edge = np.array([(min(p, q), max(p, q)) in rim_edge for p, q in zip(welded[rows][:, a].tolist(), welded[rows][:, b_].tolist())])
        weight = np.where(edge[:, None], np.minimum(weight, 2 * bary[:, o]), weight)
    c4 = np.einsum("tcd,vc->tvd", c3[rows], bary)
    unorm = np.round(bary[:, 1:] * 65535).astype(np.uint32)
    packed = (unorm[:, 0] | unorm[:, 1] << 16)
    v = len(grid)
    fine = np.stack([np.repeat(rows, v).astype(np.uint32), np.tile(packed, len(rows)), half(c4.reshape(-1, 2)),
                     np.round(weight.reshape(-1) * 65535).astype(np.uint32) | np.repeat(k[rows, 0], v).astype(np.uint32) << 16], 1)
    fine_t = (np.array(small)[None] + v * np.arange(len(rows))[:, None, None]).reshape(-1, 3).astype(np.uint32)
    covers = np.zeros(tri_n, bool)
    covers[rows] = True
    print("lid patch: %d triangles become %d, %d vertices with lid coordinates" % (len(rows), len(fine_t), len(coarse)))
    # Sample lines over the lids: same texture places as before.
    nodes = src.person["lid_patch_nodes"]
    nb = np.ascontiguousarray(nodes[:, 1]).view(np.uint16).reshape(-1, 2) / 65535
    uv = (src.uv[src.triangles[nodes[:, 0]]] * np.c_[1 - nb.sum(1), nb][..., None]).sum(1)
    tri, w, miss = t.locate(uv)
    print("lid lines: farthest from the layout %.3f" % miss.max())
    w16 = np.round(w * 65535).astype(np.uint32)
    return {"lid_patch_vertices": fine, "lid_patch_coarse": coarse, "lid_patch_nodes": np.stack([tri.astype(np.uint32), w16[:, 0] | w16[:, 1] << 16], 1),
            "lid_patch_covers": np.packbits(covers, bitorder="little"), "lid_patch_triangles": fine_t}


def write_person(a):
    t = Target(a.model, a.uv)
    src = Nobody(a.nobody, a.source)
    pool = yrnb.read(a.pool)
    assert np.array_equal(pool["cage_quads"], t.quads0) and np.array_equal(pool["cage_uvs"], t.uv0), "another pool"
    t.set_diagonals(np.unpackbits(pool["quad_diagonals"].reshape(-1), bitorder="little")[:len(t.quads)])
    keep = ~np.isin(src.part_of_triangle, LINING)
    outer = src.triangles[keep]
    index = np.nonzero(keep)[0]
    chart = Chart(src.uv, outer)
    old = lambda q: (lambda r: (index[r[0]], r[1], r[2]))(chart(q))  # noqa: E731
    t.locate = Chart(t.uv, t.triangles)
    d = np.load(a.refined)
    x0, x = t.place(d["x0"].astype(float)), t.place(d["x"].astype(float))
    offset = yhuman.offsets(x0.astype(np.float32), pool["base_cage"])
    smooth = (pool["base_cage"].astype(np.float32) + offset).astype(float)
    for level in t.shape:
        smooth = level.carry(smooth)
    moved = x - smooth
    scale = np.abs(moved).max() / 32767
    out = {"control_offset": offset, "displacement": np.round(moved / scale).astype(np.int16).view(np.uint16), "displacement_scale": np.array([[scale]], np.float32)}
    print("displacement mm: largest %.2f, step %.5f" % (1e3 * np.abs(moved).max(), 1e3 * scale))

    zones = src.person["skin_zones"].astype(float)
    tri, w, miss = old(t.uv[t.first])
    b = np.c_[1 - w.sum(1), w]
    out["skin_zones"] = np.round((zones[src.weld[src.triangles[tri]]] * b[..., None]).sum(1)).clip(0, 65535).astype(np.uint16)
    print("skin vertices outside the old layout: %d of %d" % ((miss > 0.05).sum(), len(miss)))
    out |= lid_tables(t, src, old, x)

    # Hair: roots and directions.
    p = src.person
    bary = p["strand_barycentric"].astype(float) / 65535
    ot = p["strand_triangle"].reshape(-1).astype(int)
    uv = (src.uv[src.triangles[ot]] * np.c_[1 - bary.sum(1), bary][..., None]).sum(1)
    tri, w, miss = t.locate(uv)
    all_old = Chart(src.uv, src.triangles)
    out["strand_triangle"], out["strand_barycentric"] = tri.astype(np.uint32).reshape(-1, 1), np.round(w * 65535).astype(np.uint16)
    xs, xt = src.x[src.weld], 1e3 * x[t.weld]
    before = strand_roots.Roots(xs, strand_roots.cross_normals(xs, src.triangles, src.weld), src.triangles, ot, bary)
    after = strand_roots.Roots(xt, strand_roots.cross_normals(xt, t.triangles, t.weld), t.triangles, tri, w)
    out |= strand_roots.moved(p, before, after)
    print("strand roots moved, mm: median %.2f, 99%% %.2f" % tuple(np.quantile(np.linalg.norm(before.place - after.place, axis=1), [0.5, 0.99])))
    print("strands %d, roots off the layout %d" % (len(tri), (miss > 0.05).sum()))
    fuzz = p["fuzz_table"].reshape(-1, 1).view(np.uint8).reshape(-1, 4)
    centre, _, miss = old(t.uv[t.triangles].mean(1))
    f = fuzz[centre].copy()
    way = f[:, :2].copy().view(np.int8).astype(float) / 127
    f[:, :2] = np.round(all_old.carry_direction(centre, way, t.locate, np.arange(len(centre))) * 127).astype(np.int8).view(np.uint8)
    f[~(t.locate.good) | (fuzz[centre] == 0).all(1) | (miss > 0.2)] = 0
    face = f[:, 2] < 230  # ears keep theirs
    f[face, 2] = np.round(FUZZ * f[face, 2])
    out["fuzz_table"] = np.ascontiguousarray(f).view(np.uint32).reshape(-1, 1)

    for extra in (a.eyes, a.skin, a.hair, a.settings):
        if extra:
            with np.load(extra) as e:
                out |= {k: e[k] for k in e.files if not k.startswith("_")}
    old_file, w = yhuman.Container(a.source), yhuman.Writer()
    new = set(out)
    for name, e in old_file.entries.items():
        if name in out:
            v = out[name]
            new.discard(name)
            filt = e["filter"] if e["filter"] != "paeth" or v.ndim == 4 else "none"
            w.put(name, v, e["section"], filt)
        else:
            w.copy(old_file, name, e["section"])
    for name in sorted(new):
        w.put(name, out[name], "skin")
    pool_name = yhuman.Container(a.pool).head["pool"]
    head = {k: v for k, v in old_file.head.items() if k != "entries"}
    head["pool"] = pool_name
    head["person"] = head["person"] | {"name": a.name or head["person"]["name"]}
    w.write(Path(a.out), yhuman.HUMAN_MAGIC, head)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest="what", required=True)
    q = s.add_parser("pool")
    for n in ("model", "uv", "refined", "nobody", "out"):
        q.add_argument(n)
    q.add_argument("--skin")
    q = s.add_parser("person")
    for n in ("model", "uv", "refined", "nobody", "source", "pool", "out"):
        q.add_argument(n)
    q.add_argument("--eyes")
    q.add_argument("--hair")
    q.add_argument("--settings")
    q.add_argument("--skin")
    q.add_argument("--name")
    a = p.parse_args()
    {"pool": write_pool, "person": write_person}[a.what](a)


if __name__ == "__main__":
    main()
