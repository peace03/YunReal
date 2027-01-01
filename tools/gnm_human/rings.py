"""Rings of faces and curves on the two head meshes, and the places of eye, mouth and nostril linings in the texture square."""
from __future__ import annotations

import numpy as np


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


# Nostril in the texture square (units of 1/400): centre of the left one, radius by direction in 16 steps. Same table as `delikYolu`
# in skin.slang, which darkens everything inside; the mesh therefore has to have its nostril there.
NOSTRIL = np.array([9.632, 220.468]), np.array([5.0, 4.6, 3.7, 3.4, 3.5, 3.7, 3.9, 4.2, 4.7, 5.0, 4.7, 3.9, 3.4, 3.2, 3.3, 3.8])


def nostril(q, template, inside, rim, rim_uv, sign, links):
    """Texture places of one nostril: ring by ring from the rim inwards. The first ring outside the pocket lies just within the
    dark, the next one just outside; the pocket is spread evenly between."""
    def turn(p):  # direction seen from below, with both widths of the opening made equal
        c = (p.max(0) + p.min(0)) / 2
        d = (p - c) / (p.max(0) - p.min(0))
        return np.arctan2(d[:, 2], sign * d[:, 0])

    centre, radius = NOSTRIL
    d = (rim_uv - 200) * [sign, 1] - [centre[0], centre[1] - 200]
    known, to = turn(rim), np.arctan2(d[:, 1], d[:, 0])
    shift = np.angle(np.exp(1j * (to - known)))
    order = np.argsort(known)
    known, shift = known[order], shift[order]
    places = {}
    for grow, share in ((1, 0.95), (2, 1.35)):
        g = ring(q, inside, grow)
        a = turn(template[g])
        a = a + np.interp(a, known, shift, period=2 * np.pi)
        # Same order around as in the mesh, at least a third of the even step apart.
        way = np.sign(np.angle(np.exp(1j * (np.roll(a, -1) - a))).sum())
        step = np.maximum(way * np.angle(np.exp(1j * (np.roll(a, -1) - a))), 2 * np.pi / len(g) / 3)
        b = np.r_[0, np.cumsum(step * 2 * np.pi / step.sum())[:-1]] * way
        a = b + np.angle(np.exp(1j * (a - b)).mean())
        r = share * np.interp(a, np.arange(16) * np.pi / 8, radius, period=2 * np.pi)
        for v, x, y in zip(g, r * np.cos(a), r * np.sin(a)):
            places[int(v)] = 200 + np.array([sign * (centre[0] + x), centre[1] - 200 + y])
        if grow == 1:
            held = set(places)
            free = [int(v) for v in np.unique(q[ring_faces(q, inside, 1)]) if int(v) not in held]
            at = {v: i for i, v in enumerate(free)}
            m, right = np.zeros((len(free), len(free))), np.zeros((len(free), 2))
            for v, i in at.items():
                for o in links[v]:
                    m[i, i] += 1
                    if o in at:
                        m[i, at[o]] -= 1
                    else:
                        right[i] += places[o]
            inner = np.linalg.solve(m, right)
    return places | {v: inner[i] for v, i in at.items()}


def above_the_edge(z):
    """New heights (1/400 of the map) of the shoulders: the renderer computes no light below the lower end of Nobody's own layout, which
    lies at 0.085 beside the chest. The lowest part is squeezed above it, keeping the order."""
    side = np.clip((np.abs(z[:, 0] / 400 - 0.5) - 0.12) / 0.045, 0, 1)
    end = 400 * (0.024 + (0.090 - 0.024) * side * side * (3 - 2 * side))
    top, low = 400 * 0.16, min(400 * 0.024, z[:, 1].min())
    return np.where(z[:, 1] < top, end + (z[:, 1] - low) * (top - end) / (top - low), z[:, 1])
