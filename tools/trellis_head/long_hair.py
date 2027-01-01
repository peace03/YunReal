"""Long hair for the portrait renderer: guide curves that follow the locks of a generated mesh.

usage: python -I long_hair.py grow <gnm_head.npz> <refined .npz> <target .npz> <uv .npz> <out guides .npz> [options json]
       python -I long_hair.py rows <guides .npz> <strand columns .npz> <out columns .npz> [options json]
`grow`: the mesh has the hair as thousands of locks in layers; the faces of a lock give its direction, a rule (away from the parting,
then down) gives the sign and fills smooth places. Curves run through that volume at several depths and start on the scalp. Then light is counted: hairs crossed on the way out in six directions, per guide point and
per texel of the skin.
`rows`: strands around the guides as rows of Nobody's strand table, for shaders/third_party/nobody/long_hair.slang. The short hair
and beard of the source person go.
`dense`: a head has about 100,000 hairs, fewer and thicker ones are drawn; the skin gets the shade of the real number.
Everything that says how hair looks between the strands is a design value (OPTIONS).
"""
from __future__ import annotations

import json
import os
import sys
import time

import numpy as np
from scipy import ndimage
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "mv_recon"), os.path.join(HERE, "..", "nobody_port")]

HAIR, SKIN, CLOTH = 1, 2, 3
OPTIONS = {"cell": 2.0, "soften": 1.6, "guides": 4096, "points": 24, "deep_mm": 11.0, "scalp_mm": 1.2, "rise_mm": 22.0, "hem_mm": 9.0, "space_mm": 4.5, "plain_mm": [], "dense": 2.0, "longest_mm": 330.0,
           "strands": 42000, "strand_points": 22, "radius_um": 52.0, "pigment": [2.6, 0.35], "side_mm": 3.2, "out_mm": 1.5,
           "close": 0.45, "wave_mm": 0.5, "stray": 0.03, "stray_mm": 7.0, "seed": 11}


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


class Frame:
    """Renderer frame (mm) <-> the frame of the cameras (m, GNM)."""

    def __init__(self, uv):
        self.scale, self.turn, self.move = float(uv["scale"]), uv["turn"], uv["move"]

    def into(self, x):
        return 1e3 * self.scale * x @ self.turn.T + self.move

    def back(self, p):
        return (p - self.move) @ self.turn / (1e3 * self.scale)


def flow_rule(x, n, part):
    """Away from the parting where the head is flat on top, down everywhere else. part: two ends of the line (mm)."""
    a, b = part
    t = np.clip(((x - a) @ (b - a)) / ((b - a) @ (b - a)), 0, 1)
    away = x - (a + t[:, None] * (b - a))
    away[:, 1] = 0
    far = np.linalg.norm(away, axis=1, keepdims=True)
    return flat(away / np.maximum(far, 0.1) * np.clip(1.3 - far / 90, 0.15, 1.3) + [0, -1.0, 0], n)


def strand_flow(grid, x, tri, rule, filled, plain):
    """Direction of the hair in every cell. Faces of a lock turn around it, so their normals have no part along it: the smallest axis
    of the sum of n n^T over the faces of a cell. The sign of a normal does not matter. Smooth sheets say nothing; the rule fills in, and round `plain` (x, y, z, radius; mm) where something sits in the hair."""
    p = x[tri]
    m = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    area = np.linalg.norm(m, axis=1)
    c = np.clip(np.round(grid.at(p.mean(1))).astype(int), 0, np.array(grid.shape) - 1)
    c = np.ravel_multi_index(c.T, grid.shape)
    pair = [(0, 0), (0, 1), (0, 2), (1, 1), (1, 2), (2, 2)]
    total = np.prod(grid.shape)
    blur = lambda f, s: ndimage.gaussian_filter(f.astype("f4"), s)  # noqa: E731
    tensor = [blur(np.bincount(c, m[:, i] * m[:, j] / np.maximum(area, 1e-12), total).reshape(grid.shape), 1.0) for i, j in pair]
    full = lambda t: np.stack([t[k] for k in (0, 1, 2, 1, 3, 4, 2, 4, 5)], -1).reshape(-1, 3, 3)  # noqa: E731
    value, axis = np.linalg.eigh(full([f[filled] for f in tensor]))
    line = axis[..., 0]
    clear = np.clip((value[:, 1] - value[:, 0]) / np.maximum(value[:, 2], 1e-9), 0, 1)
    rule = rule[filled]
    clear *= np.clip((np.abs((line * rule).sum(1)) - 0.45) / 0.3, 0, 1)  # cut ends and bands across the fall of the hair
    where = (np.argwhere(filled) + 0.5) * grid.cell + grid.low
    for q in plain:
        clear[np.linalg.norm(where - q[:3], axis=1) < q[3]] = 0
    parts = []
    for i, j in pair:
        f = np.zeros(grid.shape, "f4")
        f[filled] = clear * line[:, i] * line[:, j] + 0.04 * rule[:, i] * rule[:, j]
        parts.append(blur(f, 1.2)[filled])
    way = np.linalg.eigh(full(parts))[1][..., 2]
    way *= np.sign((way * rule).sum(1, keepdims=True) + 1e-9)
    print("hair cells %d, lock direction clear in %.0f %%, turned %.1f deg from the rule (median)" % (
        filled.sum(), 100 * (clear > 0.1).mean(), np.median(np.degrees(np.arccos(np.clip((way * rule).sum(1), -1, 1))))))
    far = ndimage.distance_transform_edt(~filled, return_distances=False, return_indices=True)
    out = np.zeros(grid.shape + (3,), "f4")
    out[filled] = way
    return [out[tuple(far)][..., k] for k in range(3)]


def parting(x):
    """Two ends (mm) of the parting: the valley along the middle of the height map of the hair, seen from above."""
    low = np.array([-60, -90])
    i = np.round(x[:, [0, 2]] - low).astype(int)
    ok = ((i >= 0) & (i < [121, 200])).all(1)
    top = np.full((121, 200), x[:, 1].min())
    np.maximum.at(top, tuple(i[ok].T), x[ok, 1])
    top = ndimage.gaussian_filter(ndimage.maximum_filter(top, 3), 1.5)
    dip = (top - ndimage.gaussian_filter(top, 9))[30:91]
    column, deep = dip.argmin(0), dip.min(0)
    high = top[30 + column, np.arange(200)]
    good = (high > high.max() - 32) & (deep < -1.5)
    middle = np.median(column[good])
    good &= np.abs(column - middle) < 8
    z = np.nonzero(good)[0]
    ahead = z.max()
    line = np.polyfit(z, column[z], 1)
    behind = max(ahead - 95, z.min())  # behind it the hair leaves in all directions
    return tuple(np.array([np.polyval(line, k) + 30 + low[0], high[k], k + low[1]]) for k in (ahead, behind))


def resample(curve, count):
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(curve, axis=0), axis=1))]
    return np.stack([np.interp(np.linspace(0, s[-1], count), s, curve[:, k]) for k in range(3)], 1)


def trace(seed, depth, upstream, downstream, field, o):
    """Lines through `seed` (mm) along the flow, each held at its depth under the outside. Returns points (steps, lines, 3) and who lives."""
    grid, out, head, way, share = field
    step = 2.0
    gradient = [ndimage.sobel(out, a) / (8 * o["cell"]) for a in range(3)]

    def run(sign, limit):
        p = seed.copy()
        alive, done = np.ones(len(p), bool), [p.copy()]
        live = [alive.copy()]
        walked = np.zeros(len(p))
        before, fallen = None, np.zeros(len(p), bool)
        for _ in range(int(o["longest_mm"] / step)):
            d = unit(np.stack([grid.read(w, p) for w in way], 1)) * sign
            back = np.zeros(len(p), bool)
            if before is not None:
                back = (before * d).sum(1) < 0.2  # over the parting or around the whorl
                d = unit(0.4 * before + 0.6 * d)
            before = d
            if sign > 0:  # at the hem the underside of the mesh leads across; hair ends there
                fallen |= d[:, 1] < -0.7
                back |= fallen & (d[:, 1] > -0.25)
            q = p + step * d
            slope = np.stack([grid.read(a, q) for a in gradient], 1)
            slope = unit(slope)
            q = q - np.clip(grid.read(out, q) + depth, -2.5, 2.5)[:, None] * slope
            under = o["scalp_mm"] - grid.read(head[0], q)  # stays above the scalp
            lift = unit(np.stack([grid.read(a, q) for a in head[1]], 1))
            q = q + np.clip(under, 0, 2.5)[:, None] * lift
            walked += step
            end = back | (walked > limit)
            if sign > 0:  # towards the root the sheet may thin out before the scalp
                end |= grid.read(share, q) < 0.5
            alive = alive & ~end
            p = np.where(alive[:, None], q, p)
            done.append(p.copy())
            live.append(alive.copy())
            if not alive.any():
                break
        return np.stack(done), np.stack(live)
    return run(-1.0, upstream), run(1.0, downstream)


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


def make_strands(guides, o):
    """Numbers of every strand: guide, offsets (mm), share of the guide, tip, wave, radius, tone, pigment."""
    rng = np.random.default_rng(o["seed"])
    n, g = o["strands"], len(guides)
    guide = np.concatenate([rng.permutation(g) for _ in range(n // g + 1)])[:n]
    length = np.linalg.norm(np.diff(guides, axis=1), axis=2).sum(1)[guide]
    stray = rng.random(n) < o["stray"]
    side = np.clip(rng.normal(0, 0.5, n), -1.2, 1.2) * o["side_mm"]
    out = np.clip(rng.normal(0, 0.5, n), -1.2, 1.2) * o["out_mm"]
    first = rng.random(n) * np.minimum(3.0 / length, 0.1)
    last = 1 - np.clip(np.abs(rng.normal(0, 0.55, n)), 0, 2) * o["hem_mm"] / length
    last = np.where(rng.random(n) < 0.06, 1 - rng.random(n) * 0.35, last)  # new hair and broken ends
    wave = o["wave_mm"] * (0.5 + rng.random(n)) * np.minimum(1, length / 120)
    wave = np.where(stray, o["stray_mm"] * (0.25 + rng.random(n) ** 2) * np.minimum(1, length / 160), wave)
    close = np.clip(o["close"] * (0.6 + 0.8 * rng.random(n)), 0.1, 1.1)
    radius = o["radius_um"] * np.exp(0.14 * np.clip(rng.normal(size=n), -2, 2)) * np.where(stray, 0.8, 1)
    lock = np.exp(0.10 * np.clip(rng.normal(size=g), -2, 2))[guide]
    tone = np.exp(0.13 * np.clip(rng.normal(size=n), -2, 2))
    pigment = np.stack([o["pigment"][0] * lock * np.exp(0.16 * np.clip(rng.normal(size=n), -2, 2)), np.full(n, o["pigment"][1])], 1)
    return {"guide": guide, "offset": np.stack([side, out], 1), "reach": np.stack([first, np.clip(last, 0.3, 1)], 1), "curve": np.stack([wave, radius], 1),
            "look": np.stack([close, tone], 1), "pigment": pigment}


def frames(guides, normals):
    t = unit(np.gradient(guides, axis=1))
    return flat(normals, t), t


def scalp(model, skin, tri, bare):
    """Middles of the skin triangles (mm) where hair grows: not the face, the ears, the neck or what the mesh shows as skin (`bare`)."""
    import gnm
    head = gnm.Head(model)
    base = skin[:len(head.skin_ids)]  # subdivision keeps the vertices of the cage first
    group = {k: head.skin_group(k) for k in ("skin_exterior", "ears", "eye_sockets", "nose_region")}
    ears = [base[group["ears"] & side] for side in (base[:, 0] > 0, base[:, 0] < 0)]
    top, low, mid = (np.mean([f(e) for e in ears]) for f in (lambda e: e[:, 1].max(), lambda e: e[:, 1].min(), lambda e: e[:, 2].mean()))
    eyes = base[group["eye_sockets"]].mean(0)
    at = skin[tri].mean(1)
    near = cKDTree(base).query(at, workers=-1)[1]
    # The hairline rises from the nape over the ear to the temple and to the forehead.
    line = np.interp(at[:, 2], [mid - 60, mid - 12, mid + 5, mid + 30, eyes[2] - 15], [low - 18, low - 2, top + 2, top + 12, eyes[1] + 45])
    ok = group["skin_exterior"][near] & ~group["ears"][near] & (at[:, 1] > line)
    return at[ok & ~np.isfinite(cKDTree(bare).query(at, distance_upper_bound=2.5, workers=-1)[0])]


def rooted(guides, places, reach=8.0, join=14.0):
    """Guides that begin in the air, where a lock of the mesh comes out from under another one, take the way of the nearest guide that has a root."""
    far = cKDTree(places).query(guides[:, 0])[0]
    good, loose = guides[far < reach], guides[far >= reach]
    inner = good[:, 1:-1].reshape(-1, 3)
    ahead = unit(good[:, 2:] - good[:, :-2]).reshape(-1, 3)
    gap, at = cKDTree(inner).query(loose[:, 0], k=12)
    way = unit(loose[:, 2] - loose[:, 0])
    gap = gap + 20 * ((ahead[at] * way[:, None]).sum(-1) < 0.5)
    best = gap.argmin(1)
    out = []
    for c, d, k in zip(loose, gap[np.arange(len(loose)), best], at[np.arange(len(loose)), best]):
        if d < join:
            g, j = divmod(int(k), good.shape[1] - 2)
            first = good[g, :j + 2]
            s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(first, axis=0), axis=1))]
            t = s / s[-1]
            first = first + (t * t * (3 - 2 * t))[:, None] * (c[0] - first[-1])
            out.append(resample(ndimage.gaussian_filter1d(resample(np.concatenate([first[:-1], c]), 90), 2, axis=0, mode="nearest"), good.shape[1]))
    print("guides with a root %d, joined to one of them %d, dropped %d" % (len(good), len(out), len(loose) - len(out)))
    return np.concatenate([good, np.array(out).reshape(-1, *good.shape[1:])])


def cover(guides, places, part, body, space):
    """More guides where the scalp would show: the nearest guide of the same side of the parting, moved to the bare place at its root."""
    grid, inner, lift = body
    a, b = part
    side = lambda p: np.sign((p[:, 0] - a[0]) * (b[2] - a[2]) - (p[:, 2] - a[2]) * (b[0] - a[0]))  # noqa: E731
    roots = np.nonzero(grid.read(inner, guides[:, 0]) < 3)[0]
    free = places[~np.isfinite(cKDTree(guides[roots, 0]).query(places, distance_upper_bound=space)[0])]
    chosen, taken = [], set()
    for p in free[np.random.default_rng(3).permutation(len(free))]:
        key = tuple((p // space).astype(int))
        if key not in taken:
            taken.add(key)
            chosen.append(p)
    if not chosen:
        return guides
    chosen, new = np.array(chosen), []
    for sign in (-1, 1):
        mine, own = chosen[side(chosen) == sign], roots[side(guides[roots, 0]) == sign]
        if len(mine) and len(own):
            g = guides[own[cKDTree(guides[own, 0]).query(mine)[1]]]
            s = np.concatenate([np.zeros((len(g), 1)), np.cumsum(np.linalg.norm(np.diff(g, axis=1), axis=2), 1)], 1)
            far = np.linalg.norm(mine - g[:, 0], axis=1, keepdims=True)
            k = np.clip(s / (25 + 3 * far), 0, 1)
            g = g + (1 - k * k * (3 - 2 * k))[..., None] * (mine - g[:, 0])[:, None]
            q = g.reshape(-1, 3)
            under = np.clip(0.4 + np.minimum(s, 12).reshape(-1) * 0.1 - grid.read(inner, q), 0, 8)
            new.append((q + under[:, None] * unit(np.stack([grid.read(f, q) for f in lift], 1))).reshape(g.shape))
    print("scalp: %d triangles, %d guides added where it was bare" % (len(places), sum(map(len, new))))
    return np.concatenate([guides] + new)


def grow(model, refined, target, uv_file, out, options="{}"):
    o, begin = {**OPTIONS, **json.loads(options)}, time.time()
    r, m = np.load(refined), np.load(target)
    frame = Frame(np.load(uv_file))
    skin, mesh, tri = frame.into(r["x"].astype(float)), frame.into(m["x"].astype(float)), m["tri"].astype(np.int64)
    part = m["part"].copy()
    skin_tree = cKDTree(skin)
    # Most of the hair lies under other hair and no picture shows it: it is what is unknown, off the head and next to hair.
    shown, blank = np.nonzero(part > 0)[0], np.nonzero(part == 0)[0]
    near, i = cKDTree(mesh[shown]).query(mesh[blank], distance_upper_bound=14, workers=-1)
    off = skin_tree.query(mesh[blank], distance_upper_bound=2.5, workers=-1)[0]
    part[blank[np.isfinite(near) & ~np.isfinite(off) & (part[shown[np.minimum(i, len(shown) - 1)]] == HAIR)]] = HAIR
    hair = (part == HAIR) & ~m["eye"]
    print("hair: %.1f M of %.1f M vertices, %.1f s" % (hair.sum() / 1e6, len(hair) / 1e6, time.time() - begin))
    low, high = mesh[hair].min(0), mesh[hair].max(0)
    grid = Grid(low - 6, high + 6, o["cell"])
    solid = grid.solid(mesh)
    body = grid.solid(skin, r["tris"].astype(np.int64))
    outside = distance(solid | body, o["cell"], o["soften"])
    for q in o["plain_mm"]:  # no bump where something sat in the hair
        cells = np.stack(np.meshgrid(*map(np.arange, grid.shape), indexing="ij"), -1)
        far = np.linalg.norm((cells + 0.5) * o["cell"] + grid.low - q[:3], axis=-1)
        k = np.clip(1.5 - far / q[3], 0, 1)
        outside = outside * (1 - k) + k * ndimage.gaussian_filter(outside, 4.5)
    inner = distance(body, o["cell"], 0.8)
    head = (inner, [ndimage.sobel(inner, a) for a in range(3)])
    print("solid %.0f cm3, head in the box %.0f cm3, %.1f s" % (solid.sum() * o["cell"] ** 3 / 1e3, body.sum() * o["cell"] ** 3 / 1e3, time.time() - begin))

    count = np.zeros(grid.shape, "f4")
    np.add.at(count, tuple(np.clip(np.round(grid.at(mesh[hair])).astype(int), 0, np.array(grid.shape) - 1).T), 1)
    filled = ndimage.binary_closing(count > 0, iterations=2) & (inner > 0)
    lab, _ = ndimage.label(filled)
    filled = lab == np.bincount(lab[filled]).argmax()  # not the brows
    share = ndimage.gaussian_filter(filled.astype("f4"), 0.8)
    surface = np.argwhere(filled & (np.abs(outside + 0.5 * o["cell"]) < 0.75 * o["cell"]))
    x = (surface + 0.5) * o["cell"] + grid.low
    if "part_mm" in o:
        a, b = (np.array(p, float) for p in o["part_mm"])
    else:
        a, b = parting(mesh[hair & m["seen"]])
    print("parting from", np.round(a), "to", np.round(b))
    cells = (np.stack(np.meshgrid(*map(np.arange, grid.shape), indexing="ij"), -1) + 0.5) * o["cell"] + grid.low
    slope = unit(np.stack([ndimage.sobel(outside, a_) for a_ in range(3)], -1))
    rule = flow_rule(cells.reshape(-1, 3), slope.reshape(-1, 3), (a, b)).reshape(cells.shape)
    some = np.nonzero(hair[tri].all(1))[0]
    way = strand_flow(grid, mesh, tri[some], rule, filled, o["plain_mm"])
    n = slope[tuple(surface.T)]
    field = (grid, outside, head, way, share)

    rng = np.random.default_rng(o["seed"])
    g = o["guides"]
    # Seeds: even over the outside, more of them near the surface than deep below it.
    seeds = rng.choice(len(x), g * 2)
    depth = np.clip(rng.exponential(0.33, g * 2), 0.02, 1.15) * o["deep_mm"]
    hidden = rng.random(g * 2) < 0.35  # starts below the others, not at the parting
    up = np.where(hidden, 15 + 110 * rng.random(g * 2), 400.0)
    start = x[seeds] + rng.uniform(-0.5, 0.5, (g * 2, 3)) * o["cell"] - depth[:, None] * n[seeds]
    (pu, lu), (pd, ld) = trace(start, depth, up, np.full(g * 2, 400.0), field, o)
    guides = []
    for k in range(g * 2):
        a_ = pu[:max(int(lu[:, k].sum()), 1), k][::-1]
        b_ = pd[1:max(int(ld[:, k].sum()), 1), k]
        c = np.concatenate([a_, b_])
        if len(c) * 2.0 < 25 or len(c) < 4:
            continue
        # The root end dives to the scalp over `rise_mm`, where there is scalp below it.
        s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))]
        above = grid.read(inner, c)
        down = unit(np.stack([grid.read(f, c) for f in head[1]], 1))
        if above[0] > 30:
            continue
        w = np.clip(1 - s / (o["rise_mm"] + above[0]), 0, 1) ** 2 * (3 - 2 * np.clip(1 - s / (o["rise_mm"] + above[0]), 0, 1))
        c = c - (w * (above - 0.3))[:, None] * down
        c = ndimage.gaussian_filter1d(c, 1.5, axis=0, mode="nearest")
        guides.append(resample(c, o["points"]))
        if len(guides) == g:
            break
    guides = np.array(guides)
    bare = mesh[(part == SKIN) & m["seen"]]
    ground = scalp(model, skin, r["tris"].astype(np.int64), bare)
    guides = rooted(guides, ground)
    guides = cover(guides, ground, (a, b), (grid, inner, head[1]), o["space_mm"])
    length = np.linalg.norm(np.diff(guides, axis=1), axis=2).sum(1)
    print("guides %d, length mm: 10 %% %.0f, median %.0f, 90 %% %.0f, %.1f s" % (len(guides), *np.quantile(length, [0.1, 0.5, 0.9]), time.time() - begin))
    flat_points = guides.reshape(-1, 3)
    normals = unit(np.stack([grid.read(ndimage.sobel(outside, a), flat_points) for a in range(3)], 1)).reshape(guides.shape)
    normals, along = frames(guides, normals)

    # Light: hairs crossed on the way out, from the strands themselves.
    s = make_strands(guides, o)
    across = np.cross(normals, along)
    t = np.linspace(0, 1, o["points"])
    spread = 1 - (1 - s["look"][:, :1]) * np.clip(t / 0.85, 0, 1)
    strand = guides[s["guide"]] + (s["offset"][:, :1] * spread)[..., None] * across[s["guide"]] + (s["offset"][:, 1:] * spread * np.clip(t * 6, 0, 1))[..., None] * normals[s["guide"]]
    dense = ndimage.gaussian_filter(splat(grid, strand, s["curve"][:, 1]), 0.7)
    crossed = six(dense, o["cell"] * 1e-3)
    depth6 = np.stack([grid.read(c, flat_points) for c in crossed], 1)
    open6 = [1 - ndimage.gaussian_filter(blocked(body, a, side).astype("f4"), 2.0) for a in range(3) for side in (True, False)]
    light = np.stack([grid.read(c, flat_points) for c in open6], 1)
    print("hairs crossed outwards: median %.1f, 90 %% %.1f; %.1f s" % (*np.quantile(depth6.min(1), [0.5, 0.9]), time.time() - begin))
    np.savez(out, guides=guides, normals=normals, depth=depth6, light=light, veil=veil(grid, [o["dense"] * c for c in crossed], head[1], *skin_square(model, uv_file, r)), options=json.dumps(o), part=np.stack([a, b]),
             **{f"strand_{k}": v for k, v in s.items()})
    print("%.1f s" % (time.time() - begin))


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


def octahedral(n):
    p = n / np.abs(n).sum(1, keepdims=True)
    q = np.where(p[:, 2:] >= 0, p[:, :2], (1 - np.abs(p[:, 1::-1])) * np.where(p[:, :2] >= 0, 1, -1))
    return words16(np.round(q * 32767).astype(np.int16))


def words16(a):
    return np.ascontiguousarray(a).view(np.uint32).reshape(-1)


def halves(a):
    return words16(np.asarray(a).astype(np.float16))


def rows(guides, columns, out, options="{}"):
    """Columns of brow_strands.py without the short hair and beard, with the long strands at the end; guide table, veil and counts."""
    o = {**OPTIONS, **json.loads(options)}
    g, c = np.load(guides), dict(np.load(columns))
    s = make_strands(g["guides"], o)
    kind = c["strand_kind"][:, 0] & 255
    keep = np.nonzero(kind >= 2)[0]  # brows, lashes, ears; 0 and 1 are the hair and beard of somebody else
    c = {k: v[keep] for k, v in c.items() if k.startswith("strand_")}
    n, first, m = len(s["guide"]), len(keep), o["strand_points"]
    rng = np.random.default_rng(o["seed"] + 1)
    order = np.argsort(rng.random(n))
    new = {k: np.zeros((n,) + v.shape[1:], v.dtype) for k, v in c.items()}

    def put(name, words):
        new[name][:] = np.ascontiguousarray(words.astype(np.uint32)).view(new[name].dtype).reshape(new[name].shape)
    put("strand_barycentric", words16(np.round(np.clip(s["offset"] / 8, -1, 1) * 32767).astype(np.int16)))
    put("strand_direction", s["guide"])
    put("strand_angle", halves(s["reach"]))
    put("strand_curve", halves(s["curve"]))
    put("strand_pigment", halves(s["pigment"]))
    put("strand_area", halves(s["look"]))
    put("strand_kind", (m << 8) | (rng.integers(0, 65536, n) << 16))
    put("strand_rank", np.round(order / n * 65535).astype(np.uint32) | (rng.integers(0, 32, n).astype(np.uint32) << 16))
    c = {k: np.concatenate([v, new[k]]) for k, v in c.items()}
    place, normal = g["guides"].reshape(-1, 3) / 1e3, g["normals"].reshape(-1, 3)
    byte = lambda a: np.round(np.clip(a, 0, 1) * 255).astype(np.uint8)  # noqa: E731
    deep, light = byte(np.sqrt(np.clip(g["depth"], 0, 64) / 64)), byte(g["light"])
    table = np.stack([halves(place[:, :2]), halves(np.c_[place[:, 2], np.zeros(len(place))]), octahedral(normal), words16(deep[:, :4]),
                      words16(np.c_[deep[:, 4:], light[:, 4:]]), words16(light[:, :4])], 1)
    count = int((((c["strand_kind"][:, 0] >> 8) & 255).astype(int) - 1).sum())
    print("strands %d of which long %d, segments %d" % (len(c["strand_kind"]), n, count))
    assert count < (1 << 20) - 48000, "more segments than the layers can name"
    np.savez(out, **c, long_hair=np.array([first, n, g["guides"].shape[1], m], np.uint32), hair_guides=table.astype(np.uint32), hair_veil=g["veil"])


if __name__ == "__main__":
    {"grow": grow, "rows": rows}[sys.argv[1]](*sys.argv[2:])
