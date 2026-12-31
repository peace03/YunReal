"""Gives the GNM skin mesh the texture coordinates of a Nobody head, so that every map, region and strand of the Nobody
shaders finds its place on GNM geometry.

usage: python -I correspond.py <gnm_head.npz> <mp_gnm.npz> <refined .npz> <human_pool.yhpool> <person.yhuman> <mp_nobody.npz> <out .npz>
1. The refined GNM head of a person is bent onto the finished Nobody head of the same person (landmarks, lid and lip
   curves, then closest points along the normals). Only the smooth bend is solved for, so the mesh keeps its layout.
2. Every outer vertex of the twice subdivided mesh reads the texture coordinate below it; the coordinates of the control
   mesh are the least-squares fit to them, with the linings of eyes and mouth laid out from their rings.
The coordinates belong to the topology: they are found once and used for every later person.
"""
from __future__ import annotations

import os
import sys

import numpy as np
from scipy import sparse
from scipy.sparse.linalg import splu
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gnm  # noqa: E402
from nobody_head import Nobody  # noqa: E402


def edges_of(q):
    e = np.sort(np.concatenate([q[:, [0, 1]], q[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]]]), 1)
    return np.unique(e, axis=0, return_counts=True)


def loops(edges):
    near = {}
    for a, b in edges:
        near.setdefault(int(a), []).append(int(b))
        near.setdefault(int(b), []).append(int(a))
    out, left = [], set(near)
    while left:
        s = min(left)
        line, before, at = [s], None, s
        while True:
            step = [k for k in near[at] if k != before and (k not in line or (k == s and len(line) > 2))]
            if not step or step[0] == s:
                break
            before, at = at, step[0]
            line.append(at)
        out.append(np.array(line))
        left -= set(line)
    return out


def ring_faces(q, inside, grow):
    """A set of faces grown by `grow` face rings (negative: shrunk)."""
    m = inside.copy()
    n = q.max() + 1
    for _ in range(abs(grow)):
        v = np.zeros(n, bool)
        v[q[m if grow > 0 else ~m]] = True
        m = v[q].any(1) if grow > 0 else m & ~v[q].any(1)
    return m


def ring(q, inside, grow):
    """Boundary loop of such a set."""
    e, c = edges_of(q[ring_faces(q, inside, grow)])
    return max(loops(e[c == 1]), key=len)


def laplacian(edges, n, weight=None):
    w = np.ones(len(edges)) if weight is None else weight
    a = sparse.coo_matrix((np.r_[w, w], (np.r_[edges[:, 0], edges[:, 1]], np.r_[edges[:, 1], edges[:, 0]])), shape=(n, n)).tocsr()
    d = np.asarray(a.sum(1)).ravel()
    return sparse.eye(n).tocsr() - sparse.diags(1 / np.maximum(d, 1e-12)) @ a


def normals(x, t):
    f = np.cross(x[t[:, 1]] - x[t[:, 0]], x[t[:, 2]] - x[t[:, 0]])
    n = np.stack([np.bincount(t.reshape(-1), np.repeat(f[:, k], 3), minlength=len(x)) for k in range(3)], 1)
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


def nearest_in(p, a, b, c):
    """Barycentric place of the point of triangle abc closest to p (row by row)."""
    e0, e1, d = b - a, c - a, p - a
    dot = lambda u, v: (u * v).sum(-1)  # noqa: E731
    g00, g01, g11, h0, h1 = dot(e0, e0), dot(e0, e1), dot(e1, e1), dot(d, e0), dot(d, e1)
    det = np.maximum(g00 * g11 - g01 ** 2, 1e-20)
    v, w = (g11 * h0 - g01 * h1) / det, (g00 * h1 - g01 * h0) / det
    best = np.stack([1 - v - w, v, w], -1)
    out = (best < 0).any(-1)
    options = []
    for i, j, s, t in ((0, 1, a, b), (1, 2, b, c), (2, 0, c, a)):
        k = np.clip(dot(p - s, t - s) / np.maximum(dot(t - s, t - s), 1e-20), 0, 1)
        o = np.zeros_like(best)
        o[..., i], o[..., j] = 1 - k, k
        options.append((np.linalg.norm(p - (s + k[..., None] * (t - s)), axis=-1), o))
    pick = np.argmin(np.stack([o[0] for o in options]), 0)
    edge = np.take_along_axis(np.stack([o[1] for o in options]), pick[None, ..., None], 0)[0]
    return np.where(out[..., None], edge, best)


class Closest:
    """Closest surface points on a triangle mesh whose normals agree."""

    def __init__(self, x, t, keep):
        self.x, self.t = x, t[keep]
        self.row = np.nonzero(keep)[0]
        a = x[self.t]
        f = np.cross(a[:, 1] - a[:, 0], a[:, 2] - a[:, 0])
        self.n = f / np.maximum(np.linalg.norm(f, axis=1, keepdims=True), 1e-20)
        self.smooth = normals(x, t)
        self.trees = [cKDTree(np.concatenate([a.mean(1), 12.0 * self.n], 1))]

    def __call__(self, p, n):
        _, near = self.trees[0].query(np.concatenate([p, 12.0 * n], 1), k=6, workers=-1)
        a = self.x[self.t[near]]
        b = nearest_in(np.repeat(p[:, None], near.shape[1], 1), a[:, :, 0], a[:, :, 1], a[:, :, 2])
        q = (a * b[..., None]).sum(2)
        k = np.linalg.norm(q - p[:, None], axis=2).argmin(1)
        r = np.arange(len(p))
        tri = near[r, k]
        m = (self.smooth[self.t[tri]] * b[r, k][..., None]).sum(1)
        return self.row[tri], b[r, k], q[r, k], m / np.maximum(np.linalg.norm(m, axis=1, keepdims=True), 1e-12)


def similarity(a, b, w):
    w = w / w.sum()
    ca, cb = w @ a, w @ b
    u, s, vt = np.linalg.svd((b - cb).T @ ((a - ca) * w[:, None]))
    r = u @ np.diag([1, 1, np.sign(np.linalg.det(u @ vt))]) @ vt
    k = np.trace(r.T @ ((b - cb).T @ ((a - ca) * w[:, None]))) / (w @ ((a - ca) ** 2).sum(1))
    return k, r, cb - k * r @ ca


def along(curve, start, share):
    """Points of a closed curve at the given shares of its length, from its vertex `start`."""
    c = np.roll(curve, -start, 0)
    c = np.concatenate([c, c[:1]])
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))]
    return np.stack([np.interp(share * s[-1], s, c[:, k]) for k in range(c.shape[1])], 1)


def match_ring(source, target):
    """Partner of every vertex of one closed curve on another: both start at the inner corner, run the same way, and the
    share of the way is taken between the two corners (smallest and largest |x|)."""
    def corners(c):
        i, j = np.abs(c[:, 0]).argmin(), np.abs(c[:, 0]).argmax()
        return i, j
    if (np.sign(source[:, 0]).min() < 0) and source[:, 0].max() > 0:  # mouth
        corners = lambda c: (c[:, 0].argmin(), c[:, 0].argmax())  # noqa: E731
    def order(c):
        i, _ = corners(c)
        k = (np.arange(len(c)) + i) % len(c)
        d = c[k]
        area = np.sum(d[:, 0] * np.roll(d[:, 1], -1) - np.roll(d[:, 0], -1) * d[:, 1])
        return k if area * np.sign(d[:, 0].mean() if abs(d[:, 0].mean()) > 5 else 1) > 0 else np.r_[k[:1], k[1:][::-1]]
    ks, kt = order(source), order(target)
    s, t = source[ks], np.concatenate([target[kt], target[kt][:1]])
    s = np.concatenate([s, s[:1]])
    ls, lt = (np.r_[0, np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))] for c in (s, t))
    js, jt = corners(source[ks])[1], corners(target[kt])[1]
    half = np.interp(ls[:-1], [0, ls[js], ls[-1]], [0, lt[jt], lt[-1]])
    row = np.clip(np.searchsorted(lt, half, side="right") - 1, 0, len(lt) - 2)
    f = (half - lt[row]) / np.maximum(lt[row + 1] - lt[row], 1e-12)
    out = np.zeros((len(source), 3))
    out[ks] = np.stack([kt[row], np.r_[kt, kt[:1]][row + 1], f], 1)
    return out  # rows of target a, b and the share between them


def main(model, map_gnm, refined, pool, person, map_nobody, out):
    head = gnm.Head(model)
    fit = np.load(refined)
    nob = Nobody(pool, person)
    levels = head.levels(2)
    c1, c2 = (gnm.carry_matrix(l) for l in levels)
    carry = (c2 @ c1).tocsr()
    q = head.skin_quads
    n = len(head.skin_ids)
    fine_t = gnm.triangles(levels[1].fine_q)
    template = 1e3 * head.v[head.skin_ids]
    x0 = 1e3 * fit["x0"].astype(float)

    # Landmarks set the common frame.
    a, b = np.load(map_gnm), np.load(map_nobody)
    ids = head.to_skin[a["ids"]]
    ok = (ids >= 0).all(1)
    base = nob.weld[nob.triangles]
    goal = (nob.x[base[b["tri"]]] * b["bary"][..., None]).sum(1)
    pick = sparse.csr_matrix((a["bary"].reshape(-1), (np.repeat(np.arange(468), 3), np.maximum(ids, 0).reshape(-1))), shape=(468, n))
    lw = ok / (1 + (1e3 * a["spread"] / 1.5) ** 2 + (1e3 * b["spread"] / 1.5) ** 2)
    k, r, t = similarity(pick @ x0, goal, lw)
    x = k * x0 @ r.T + t
    gap = np.linalg.norm(pick @ x - goal, axis=1)[lw > 0.2]
    print("frame: scale %.4f, turn %.2f deg, landmark gap mm median %.2f 90%% %.2f" % (k, np.degrees(np.arccos((np.trace(r) - 1) / 2)), np.median(gap), np.quantile(gap, 0.9)))
    size = k

    # Curves: back and front edge of the lids, line between the lips.
    socket, sock = head.skin_group("eye_sockets"), head.skin_group("mouth_sock")
    lips = lambda name: np.concatenate([nob.curve("agiz", name, "L", closed=False), nob.curve("agiz", name, "R", closed=False)[1:-1][::-1]])  # noqa: E731
    pairs, inner = [], []  # (GNM ring, Nobody ring); (faces, first ring, Nobody rings from there inwards)
    for side, sign in (("L", 1), ("R", -1)):
        inside = (socket & (template[:, 0] * sign > 0))[q].all(1)
        pairs += [(ring(q, inside, 0), nob.curve("goz", "B", side)), (ring(q, inside, 1), nob.curve("goz", "F", side))]
        inner.append((inside, 0, [nob.curve("goz", k, side) for k in ("B", "I1", "I2")]))
    pairs.append((ring(q, sock[q].all(1), 2), lips("C")))
    inner.append((sock[q].all(1), 2, [lips(k) for k in ("C", "i1", "i2")]))
    held = [(g, m, match_ring(x[g], nob.x[c]), c) for (g, c) in pairs for m in [np.arange(len(g))]]

    # Seam: the centre line of the back and the crown, up to where Nobody ends it.
    centre = np.abs(template[:, 0]) < 0.3
    e, c = edges_of(q)
    line = e[centre[e].all(1)]
    rim = np.unique(e[c == 1])
    back = [v for v in rim if centre[v] and template[v, 2] < 0][0]
    names = [f"g/23/{31 - j}" for j in range(32)] + [f"t/0/{6 - j}" for j in range(4)]
    chain = np.array([nob.ids[k] for k in names])
    m0 = len(nob.names)
    for level in nob.levels:
        key = {(int(a), int(b)): m0 + i for i, (a, b) in enumerate(zip(level.a, level.b))}
        chain = np.array([v for a, b in zip(chain[:-1], chain[1:]) for v in (a, key[(min(a, b), max(a, b))])] + [chain[-1]])
        m0 = level.fine_n
    path, seen = [back], {back}
    links = {}
    for a, b in line:
        links.setdefault(int(a), []).append(int(b))
        links.setdefault(int(b), []).append(int(a))
    while True:
        step = [v for v in links[path[-1]] if v not in seen]
        if not step:
            break
        path.append(step[0]); seen.add(step[0])
    path = np.array(path)
    end = int(np.linalg.norm(x[path] - nob.x[chain[-1]], axis=1).argmin())
    path = path[:end + 1]
    seam_x = nob.x[chain]
    sa, sb = seam_x[:-1], seam_x[1:]

    def on_seam_curve(v):
        f = np.clip(((v[:, None] - sa) * (sb - sa)).sum(2) / ((sb - sa) ** 2).sum(1), 0, 1)
        j = np.linalg.norm(v[:, None] - (sa + f[..., None] * (sb - sa)), axis=2).argmin(1)
        f = f[np.arange(len(v)), j]
        return j, f, seam_x[j] + f[:, None] * (seam_x[j + 1] - seam_x[j])

    # Bend.
    near = 49751  # vertices of the first subdivision come first in the second
    look = carry[:near]
    lining = np.zeros(n)
    lining[np.unique(q[socket[q].all(1)])] = 1
    lining[np.unique(q[sock[q].all(1)])] = 1
    outer = look @ lining < 0.3
    lap = laplacian(edges_of(q)[0], n)
    front = np.isin(nob.part_of_triangle, ["goz/B", "goz/I1", "goz/I2", "agiz/i1", "agiz/i2", "agiz/i3", "agiz/ic"] + [f"agiz/{c}" for c in ("g1", "g2", "g3", "g4", "b1", "b2")], invert=True)
    find = Closest(nob.x, base, front)
    e, c = edges_of(nob.quads)
    border = np.zeros(len(nob.x), bool)
    border[e[c == 1]] = True
    hold = sparse.vstack([sparse.csr_matrix((np.ones(len(g)), (np.arange(len(g)), g)), shape=(n, n))[:len(g)] for g, _, _, _ in held])
    hold_to = np.concatenate([nob.x[c[m[:, 0].astype(int)]] * (1 - m[:, 2:]) + nob.x[c[m[:, 1].astype(int)]] * m[:, 2:] for _, _, m, c in held])
    tie = sparse.csr_matrix((np.ones(len(path)), (np.arange(len(path)), path)), shape=(len(path), n))
    y = x.copy()
    for stiff, reach in ((300, 30), (100, 20), (30, 12), (30, 8), (10, 6), (10, 5), (3, 4), (3, 4), (1.5, 3), (1.5, 3)):
        p, nn = look @ y, normals(carry @ y, fine_t)[:near]
        tri, bary, to, m = find(p, nn)
        w = outer * ((nn * m).sum(1) > 0.5) * ~border[base[tri]].any(1) / (1 + (np.linalg.norm(to - p, axis=1) / reach) ** 4)
        tie_to = on_seam_curve(y[path])[2]
        tie_to[-1] = seam_x[-1]
        tw = (y[path, 1] > seam_x[0, 1] + 5).astype(float)
        lm = 3.0 * lw if stiff > 5 else 0.6 * lw
        a_ = (look.T @ sparse.diags(0.25 * w) @ look + pick.T @ sparse.diags(lm) @ pick + 4.0 * hold.T @ hold + 4.0 * tie.T @ sparse.diags(tw) @ tie + stiff * lap.T @ lap + 1e-6 * sparse.eye(n)).tocsc()
        d = splu(a_).solve(np.asarray(look.T @ (0.25 * w[:, None] * (to - look @ x)) + pick.T @ (lm[:, None] * (goal - pick @ x)) + 4.0 * hold.T @ (hold_to - hold @ x) + 4.0 * tie.T @ (tw[:, None] * (tie_to - tie @ x))))
        y = x + d
        g = np.linalg.norm(to - p, axis=1)[w > 0.3]
        print("bend: stiffness %g, used %.0f%%, distance mm median %.2f 95%% %.2f" % (stiff, 100 * (w > 0.3).sum() / outer.sum(), np.median(g), np.quantile(g, 0.95)), flush=True)

    # Cut the control mesh there and subdivide the chart.
    left = template[q][:, :, 0].mean(1) > 0
    cut = {int(v): n + i for i, v in enumerate(path[:-1])}
    qc = q.copy()
    for f in np.nonzero(~left)[0]:
        qc[f] = [cut.get(int(v), v) for v in q[f]]
    nc = n + len(cut)
    chart = gnm.cage.levels(nc, qc, {}, 2)
    k1, k2 = (gnm.carry_matrix(l) for l in chart)
    kc = (k2 @ k1).tocsr()
    weld = np.zeros(chart[1].fine_n, int)
    weld[chart[1].fine_q.reshape(-1)] = levels[1].fine_q.reshape(-1)
    first = chart[0].fine_n
    side = np.zeros(chart[1].fine_n, bool)
    side[chart[1].fine_q[np.repeat(left, 16)].reshape(-1)] = True

    # Coordinates (in 1/400 of the map) below every outer vertex.
    p, nn = carry @ y, normals(carry @ y, fine_t)
    uv = 400 * nob.uv
    want, trust = np.zeros((first, 2)), np.zeros(first)
    nob_left = uv[nob.triangles][:, :, 0].mean(1) > 200
    lin = kc[:first] @ np.r_[lining, np.zeros(nc - n)]
    for s in (True, False):
        rows = np.nonzero((side[:first] == s) & (lin < 0.3))[0]
        tri, bary, to, m = Closest(nob.x, base, front & (nob_left == s))(p[weld[rows]], nn[weld[rows]])
        want[rows] = (uv[nob.triangles[tri]] * bary[..., None]).sum(1)
        g = np.linalg.norm(to - p[weld[rows]], axis=1)
        trust[rows] = ((nn[weld[rows]] * m).sum(1) > 0.6) * ~border[base[tri]].any(1) / (1 + (g / 1.0) ** 4)
    # Seam rows: place along the Nobody seam.
    ec, cc = edges_of(chart[0].fine_q)
    rim_fine = np.zeros(first, bool)
    rim_fine[ec[cc == 1]] = True
    on_seam = rim_fine & (np.abs((c1 @ template)[weld[:first], 0]) < 0.3) & ((c1 @ template)[weld[:first], 2] < 60)
    rows = np.nonzero(on_seam)[0]
    v = p[weld[rows]]
    j, f, _ = on_seam_curve(v)
    copies = {}
    for i, w in enumerate(nob.weld):
        copies.setdefault(int(w), []).append(i)
    u_of = lambda w, s: uv[max(copies[int(w)], key=lambda i: uv[i, 0] if s else -uv[i, 0])]  # noqa: E731
    want[rows] = [(1 - g) * u_of(chain[i], side[r_]) + g * u_of(chain[i + 1], side[r_]) for r_, i, g in zip(rows, j, f)]
    low = v[:, 1] < nob.x[chain[0], 1] + 2
    trust[rows] = np.where(low, 0, 30.0)
    # Linings, ring by ring.
    fixed, fixed_uv = [], []
    ring_uv = lambda c, m: uv[[copies[int(k)][0] for k in c]][m[:, 0].astype(int)] * (1 - m[:, 2:]) + uv[[copies[int(k)][0] for k in c]][m[:, 1].astype(int)] * m[:, 2:]  # noqa: E731
    links = {}
    for a, b in edges_of(q)[0]:
        links.setdefault(int(a), []).append(int(b))
        links.setdefault(int(b), []).append(int(a))
    for faces, start, curves in inner:
        g = ring(q, faces, start)
        m = match_ring(y[g], nob.x[curves[0]])
        lines = [ring_uv(c, m) for c in curves]
        done = set(int(v) for v in np.unique(q[ring_faces(q, faces, start)])) - set(int(v) for v in g)
        at = {int(v): i for i, v in enumerate(g)}
        middle = lines[2].mean(0)
        for depth in range(14):
            k = min(depth, 4) / 2
            row = lines[min(int(k), 1)] * (1 - (k - min(int(k), 1))) + lines[min(int(k), 1) + 1] * (k - min(int(k), 1))
            fixed += list(at); fixed_uv += [middle + 0.93 ** max(0, depth - 4) * (row[i] - middle) for i in at.values()]
            step = {}
            for v, i in at.items():
                for o in links[v]:
                    if o in done and o not in step:
                        step[o] = i
            done -= set(step)
            at = step
    fixed, fixed_uv = np.array(fixed), np.array(fixed_uv)
    print("lining vertices set", len(fixed), "deeper ones", int(lining.sum()) - len(fixed))

    # Solve: data + even spacing (relative to the bent surface: mean-value weights would do; inverse lengths are enough).
    ec, _ = edges_of(qc)
    y_cut = np.concatenate([y, y[path[:-1]]])
    length = np.linalg.norm(y_cut[ec[:, 0]] - y_cut[ec[:, 1]], axis=1)
    even = laplacian(ec, nc, 1 / np.maximum(length, 0.3))
    look = kc[:first]
    hold = sparse.csr_matrix((np.ones(len(fixed)), (np.arange(len(fixed)), fixed)), shape=(len(fixed), nc))
    soft = np.full(nc, 0.05)
    tri_c = gnm.triangles(chart[0].fine_q)
    for turn in range(12):
        a_ = (look.T @ sparse.diags(trust) @ look + 5.0 * hold.T @ hold + even.T @ sparse.diags(soft) @ even + 1e-9 * sparse.eye(nc)).tocsc()
        z = splu(a_).solve(np.asarray(look.T @ (trust[:, None] * want) + 5.0 * hold.T @ fixed_uv))
        w = (look @ z)[tri_c]
        g, m = w[:, 1] - w[:, 0], w[:, 2] - w[:, 0]
        area = (g[:, 0] * m[:, 1] - g[:, 1] * m[:, 0]) / 2
        bad = area <= 1e-5
        hit = np.unique(tri_c[bad])
        lined = look @ np.r_[lining, np.zeros(nc - n)] > 0.3
        print("layout: turned triangles %d, of them outside %d" % (bad.sum(), (~lined[tri_c[bad]].any(1)).sum()))
        if not bad.any():
            break
        touch = np.asarray((abs(look[hit]) > 1e-3).sum(0)).ravel() > 0
        soft[touch] *= 3
        trust[hit] *= 0.3
    miss = np.linalg.norm(look @ z - want, axis=1)[trust > 0.5]
    print("layout miss (map units, about 1.15 mm) median %.3f 95%% %.3f" % (np.median(miss), np.quantile(miss, 0.95)))
    np.savez(out, uv=z / 400, uv_quads=qc, weld=np.r_[np.arange(n), path[:-1]], scale=size, turn=r, move=t, bent=y, lining=lining)


if __name__ == "__main__":
    main(*sys.argv[1:])
