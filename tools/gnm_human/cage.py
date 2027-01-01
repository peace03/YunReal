"""Rebuilds the MIT control mesh ("kafes") of Nobody and its three Catmull-Clark levels offline.

Topology is an independent Python port of src/kafes/ag.ts, kesik.ts, bolme.ts and kosegen.ts; the two number tables (cage
UVs and quad diagonals) are read from the original source files as text. The engine repeats the subdivision at load time.
"""
from __future__ import annotations

import base64
import re
from pathlib import Path

import numpy as np

N, A, R = 23, 8, 31
RINGS = {
    "goz": ["I2", "I1", "B", "F", "P", "C", "H", "S"],
    "agiz": ["b2", "b1", "g4", "g3", "g2", "g1", "i3", "i2", "i1", "C", "M", "V", "D1", "D2", "D3"],
    "burun": ["N0", "N1"], "delik": ["d3", "d2", "d1"], "kulak": ["K7", "K6", "K5", "K4", "K3", "K2", "K1"],
}


def outline(c0, c1, r0, r1, half):
    m = (r0 + r1) // 2
    p = [] if half else [(c0, j) for j in range(m, r0, -1)]
    p += [(i, r0) for i in range(c0, c1)] + [(c1, j) for j in range(r0, r1)] + [(i, r1) for i in range(c1, c0, -1)]
    return p + ([(c0, r1)] if half else [(c0, j) for j in range(r1, m, -1)])


OUTLINE = {"goz": outline(3, 8, 5, 9, False), "agiz": outline(0, 5, 12, 18, True), "burun": outline(0, 3, 8, 12, True),
           "delik": outline(1, 3, 2, 4, False), "kulak": outline(13, 15, 6, 12, False)}


def build_cage():
    ids, names, q, part = {}, [], [], []

    def vid(a):
        if a not in ids:
            ids[a] = len(names)
            names.append(a)
        return ids[a]

    inside = lambda i, j, c0, c1, r0, r1: c0 <= i < c1 and r0 <= j < r1  # noqa: E731
    for side in (1, -1):
        e = "/L" if side > 0 else "/R"

        def quad(p, a, b, c, d):
            q.append((a, b, c, d) if side > 0 else (a, d, c, b))
            part.append(p)

        g = lambda i, j: vid(f"g/{i}/{j}{'' if i in (0, N) else e}")  # noqa: E731

        def grid(p, at, c0, c1, r0, r1, skip=None):
            for j in range(r0, r1):
                for i in range(c0, c1):
                    if not (skip and skip(i, j)):
                        quad(p, at(i, j), at(i, j + 1), at(i + 1, j + 1), at(i + 1, j))

        grid("g", g, 0, N, 0, R, lambda i, j: inside(i, j, 3, 8, 5, 9) or inside(i, j, 0, 5, 12, 18) or
             inside(i, j, 0, 3, 8, 12) or inside(i, j, 13, 15, 6, 12))

        def top(i, k):
            if k == 0:
                return g(i, 0)
            if k == N - 2 * A:
                return g(N - i, 0)
            return g(A + k, 0) if i == A else vid(f"t/{i}/{k}{e if i else ''}")

        grid("t", lambda i, j: top(i, N - 2 * A - j), 0, A, 0, N - 2 * A)

        def rings(block, at, half):
            c = OUTLINE[block]
            m = len(c)
            outer = [at(i, j) for i, j in c]
            loops = [[vid(f"{block}/{h}/{k}{'' if half and k in (0, m - 1) else e}") for k in range(m)] for h in RINGS[block]]
            loops.append(outer)
            for h in range(len(loops) - 1, 0, -1):
                for k in range(m - 1 if half else m):
                    n = (k + 1) % m
                    quad(f"{block}/{RINGS[block][h - 1]}", loops[h][k], loops[h - 1][k], loops[h - 1][n], loops[h][n])
            return loops

        def cap(block, ring, c0, c1, r0, r1, half):
            table = {ij: ring[k] for k, ij in enumerate(OUTLINE[block])}
            grid(f"{block}/ic", lambda i, j: table[(i, j)] if (i, j) in table else
                 vid(f"{block}/ic/{i}/{j}{'' if half and i == c0 else e}"), c0, c1, r0, r1)

        rings("goz", g, False)
        cap("agiz", rings("agiz", g, True)[0], 0, 5, 12, 18, True)
        nose = rings("burun", g, True)
        b0 = {(i, j - 8): nose[0][k] for k, (i, j) in enumerate(OUTLINE["burun"])}
        bat = lambda i, j: b0[(i, j)] if (i, j) in b0 else vid(f"burun/ic/{i}/{j}{e if i else ''}")  # noqa: E731
        grid("burun/ic", bat, 0, 3, 0, 4, lambda i, j: inside(i, j, 1, 3, 2, 4))
        cap("delik", rings("delik", bat, False)[0], 1, 3, 2, 4, False)
        cap("kulak", rings("kulak", g, False)[0], 13, 15, 6, 12, False)
    sharp = {}

    def line(a, s):
        for x, y in zip(a, a[1:]):
            sharp[tuple(sorted((ids[x], ids[y])))] = s

    for e in ("/L", "/R"):
        def ring(b, h, a, z, m=99):
            v = [f"{b}/{h}/{(a + i) % m}" for i in range(z - a + 1)]
            return [x if x in ids else x + e for x in v]
        line(ring("goz", "F", 0, 18, 18), 1.0)
        line(ring("goz", "B", 0, 18, 18), 1.0)
        line(ring("goz", "C", 1, 9, 18), 0.9)
        line(ring("agiz", "V", 0, 16), 0.35)
        line([f"g/{i}/{j}{e if i else ''}" for i, j in OUTLINE["burun"][4:8]], 0.6)
        line(ring("delik", "d1", 0, 8, 8), 0.4)
    return np.array(q, np.int64), names, ids, part, sharp


def cut_cage(q, ids, part):
    """UV seam: the back/top centre line and the mouth bag get their own vertex copies."""
    bag = {"agiz/ic", "agiz/b2", "agiz/b1", "agiz/g4", "agiz/g3", "agiz/g2", "agiz/g1", "agiz/i3"}
    chain = [ids[f"g/{N}/{31 - j}"] for j in range(32)] + [ids[f"t/0/{6 - t}"] for t in range(4)]
    seam = set(chain[:-1])
    half = len(q) // 2
    no, orig, out = {}, [], np.zeros_like(q)
    for turn in (0, 1):
        for f, face in enumerate(q):
            for j, v in enumerate(face):
                t = 2 if part[f] in bag else 1 if (v in seam and f >= half) else 0
                if turn == 0 and t:
                    continue
                key = (int(v), t)
                if key not in no:
                    no[key] = len(orig)
                    orig.append(int(v))
                out[f, j] = no[key]
    return out, np.array(orig)


class Level:
    """One Catmull-Clark step with semi-sharp creases. New vertex order: old vertices, edges, faces."""

    def __init__(self, n, q, sharp):
        flat = q.reshape(-1)
        nxt = np.roll(q, -1, 1).reshape(-1)
        lo, hi = np.minimum(flat, nxt), np.maximum(flat, nxt)
        key = lo * (1 << 32) + hi
        uniq, first, inv = np.unique(key, return_index=True, return_inverse=True)
        order = np.argsort(first)
        rank = np.empty_like(order)
        rank[order] = np.arange(len(order))
        ye = rank[inv.reshape(-1)]
        m = len(uniq)
        self.n, self.q, self.m, self.F = n, q, m, len(q)
        self.a, self.b = lo[first[order]], hi[first[order]]
        face = np.repeat(np.arange(len(q)), 4)
        self.f0 = face[first[order]]
        cnt = np.bincount(ye, minlength=m)
        self.f1 = np.full(m, -1)
        second = np.ones(len(ye), bool)
        second[first[order]] = False
        self.f1[ye[second]] = face[second]
        s = np.where(cnt == 1, 9.0, 0.0)
        for e in range(m) if sharp else ():
            if s[e] == 0:
                s[e] = sharp.get((int(self.a[e]), int(self.b[e])), 0.0)
        self.s = s
        self.sharp = {}
        for e in np.nonzero((s > 1) & (cnt == 2))[0]:
            self.sharp[(int(self.a[e]), n + int(e))] = s[e] - 1
            self.sharp[(int(self.b[e]), n + int(e))] = s[e] - 1
        E = n + ye.reshape(-1, 4)
        z = n + m + np.arange(len(q))
        Q = np.stack([q[:, 0], E[:, 0], z, E[:, 3], E[:, 0], q[:, 1], E[:, 1], z, z, E[:, 1], q[:, 2], E[:, 2], E[:, 3], z,
                      E[:, 2], q[:, 3]], 1)
        self.fine_q = Q.reshape(-1, 4)
        self.fine_n = n + m + len(q)

    def carry(self, x):
        n, q, m = self.n, self.q, self.m
        X = x[q]
        ft = X.sum(1)
        d = x.shape[1]

        def scatter(idx, val):
            return np.stack([np.bincount(idx, val[:, k], minlength=n) for k in range(d)], 1)

        C = scatter(q.reshape(-1), np.roll(X, -2, 1).reshape(-1, d))
        a, b, s = self.a, self.b, self.s
        t = np.minimum(1, s)[:, None]
        pair = x[a] + x[b]
        other = ft[self.f0] + np.where(self.f1[:, None] >= 0, ft[self.f1], 0)
        ey = (0.375 + 0.125 * t) * pair + np.where(t < 1, (1 - t) / 16 * (other - 2 * pair), 0)
        K = scatter(a, x[b]) + scatter(b, x[a])
        w = (s > 0).astype(float)[:, None]
        Z = scatter(a, x[b] * w) + scatter(b, x[a] * w)
        k = (np.bincount(a, minlength=n) + np.bincount(b, minlength=n)).astype(float)[:, None]
        sn = np.bincount(a, w[:, 0], minlength=n) + np.bincount(b, w[:, 0], minlength=n)
        ss = np.bincount(a, s, minlength=n) + np.bincount(b, s, minlength=n)
        r = np.where(sn >= 2, np.minimum(1, ss / np.maximum(sn, 1)), 0)[:, None]
        smooth = x * (1 - 7 / (4 * k)) + 1.5 / (k * k) * K + 0.25 / (k * k) * C
        crease = np.where(sn[:, None] == 2, 0.75 * x + 0.125 * Z, x)
        vy = np.where(r < 1, (1 - r) * smooth, 0) + np.where(r > 0, r * crease, 0)
        return np.concatenate([vy, ey, 0.25 * ft])


def levels(n, q, sharp, count=3):
    out = []
    for _ in range(count):
        L = Level(n, q, sharp)
        out.append(L)
        n, q, sharp = L.fine_n, L.fine_q, L.sharp
    return out


def source_string(path: Path, name: str) -> bytes:
    m = re.search(rf"const {name} = '([A-Za-z0-9+/=]+)'", path.read_text(encoding="utf-8"))
    s = m.group(1)
    return base64.b64decode(s + "=" * (-len(s) % 4))


def nibble_reader(data: bytes):
    d = [v for b in data for v in (b & 15, b >> 4)] + [0] * 8
    p = [0]

    def nib():
        p[0] += 1
        return d[p[0] - 1]

    def read():
        u = nib()
        if u < 15:
            return u
        u = nib() << 4 | nib()
        if u < 255:
            return u + 15
        return nib() << 12 | nib() << 8 | nib() << 4 | nib()
    return read


def diagonals(src: Path, faces: int) -> np.ndarray:
    read, out, i, v = nibble_reader(source_string(src / "kafes/kosegen.ts", "D")), np.zeros(faces, np.uint8), 0, 0
    i = read()
    while i < faces:
        v ^= 1
        n = read() + 1
        if v:
            out[i:i + n] = 1
        i += n
    return out


def triangles(q, diag):
    a, b, c, d = q.T
    k = diag.astype(bool)
    return np.stack([a, b, np.where(k, c, d), np.where(k, a, b), c, d], 1).reshape(-1, 3)
