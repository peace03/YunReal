"""Eyelids after the portrait: edges on the contour of the eye, lids on the eyeball, a fold that is folded.

usage: python -I lid_shape.py <pool .yhpool> <packed person .yhuman> <source person .yhuman> <human_pool.yhpool> <refined .npz> <uv .npz>
                              <views .json> <face_landmarker.task> <out refined .npz> <out settings .npz> [debug .png]
Runs on any shape that carries the layout of Nobody (lid curves, wet edge ring) and has a front portrait:
1. The detector's contour of the eye is where eyeball and lid meet in the picture. The front edge of the upper lid and the wet edge of
   the lower one are laid on it, at the distance from the eyeball a lid of normal thickness has. The skin around follows smoothly.
2. The fold is traced in the picture as the dark line over the contour. Between the edge and a few millimetres over the fold the lid
   is rebuilt: a strip that lies on the eyeball, a step back at the fold, skin that hangs over it.
Output: the refined head with new places, and `person_settings` with the height of the fold as the renderer measures it.
"""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage, sparse
from scipy.sparse import csgraph  # noqa: F401 (sparse.csgraph)
from scipy.interpolate import PchipInterpolator, make_interp_spline
from scipy.sparse.linalg import splu
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import yrnb  # noqa: E402
from brow_strands import Front  # noqa: E402
from eye_parts import halves, nodes, surface, wet_edges  # noqa: E402
from lid_fold import FIRST, FOLD_X, MIDDLE, dark_line  # noqa: E402
from nobody_head import Nobody  # noqa: E402
from pack_gnm import Chart  # noqa: E402
from view_inputs import detector, landmarks  # noqa: E402

# Landmarks from the outer to the inner corner, left eye of the person first.
UPPER = ((263, 466, 388, 387, 386, 385, 384, 398, 362), (33, 246, 161, 160, 159, 158, 157, 173, 133))
LOWER = ((263, 249, 390, 373, 374, 380, 381, 382, 362), (33, 7, 163, 144, 145, 153, 154, 155, 133))
# Design values, mm: eyeball (eye.slang), film between eyeball and wet edge, thickness of the lid margins, width of the lower margin in
# the picture, how far before the centre of the eyeball the corners lie (inner, outer).
BALL, FILM, UPPER_LID, LOWER_LID, MARGIN, CORNERS = 11.6, 0.15, 1.35, 1.2, 0.65, (6.5, 3.5)
SKIN, STEP, HANG, ABOVE = 0.55, 0.6, 0.2, 4.0  # lid skin at the fold over the edge, step at the fold, overlap, end of the rebuilt part
LINING = 1.2  # mm the inner side of the lids is moved back, out of the way of the thinner margins
REACH = 13.0  # mm round the eye that follow the edges

# Design values, words 72.. of person_settings. Line of the open fold: darkness (ln), groove (mm), half width (mm), darkness at the roots
# of the lashes: the shape carries the fold, a little dirt and blood remains. Nostril reach, light under the nose, ln of melanin and
# blood at the lid edge. Caruncle brightness and redness, lid margin redness and brightness.
LOOK = ((0.45, 0.02, 0.2, 2.2), (5.4, 0.0, 0.7, -0.9), (1.2, 0.0, 0.1, 0.8))


class Camera:
    """Front portrait: places in mm <-> picture and depth (mm towards the camera, measured from a centre)."""

    def __init__(self, front, centre):
        self.front, self.move, (turn, self.k) = front, front.frame[0], front.frame[1:]
        self.way = front.turn @ turn.T / self.k  # mm of the renderer -> m of the camera
        self.t = front.cam[3:6] - self.way @ self.move
        self.centre = self.way @ centre + self.t
        self.behind = self.way[2] * self.k  # direction away from the camera

    def to(self, q):
        c = q @ self.way.T + self.t
        return self.front.f * c[..., :2] / c[..., 2:] + self.front.size / 2, (self.centre[2] - c[..., 2]) * self.k

    def back(self, px, depth):
        z = self.centre[2] - depth / self.k
        c = np.concatenate([(px - self.front.size / 2) / self.front.f * z[..., None], z[..., None]], -1)
        return (c - self.t) @ self.way * self.k ** 2

    def on_ball(self, px, radius, corner):
        """Places behind picture points at a distance from the centre, not deeper than `corner` mm before it."""
        depth = np.full(px.shape[:-1], 8.0)
        for _ in range(4):
            p = self.back(px, depth)
            side = np.linalg.norm((p @ self.way.T + self.t - self.centre)[..., :2] * self.k, axis=-1)
            ball = np.sqrt(np.maximum(radius ** 2 - side ** 2, 0))
            depth = np.logaddexp(ball / 0.6, corner / 0.6) * 0.6
        return self.back(px, depth)


def along(p):
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))]
    return s / s[-1]


def contour(points, count=400):
    """Even points on a smooth line through landmarks."""
    s = along(points)
    line = make_interp_spline(s, points, k=3)(np.linspace(0, 1, count))
    line = np.stack([ndimage.gaussian_filter1d(line[:, k], 6, mode="nearest") for k in (0, 1)], 1)
    line[[0, -1]] = points[[0, -1]]
    return np.stack([np.interp(np.linspace(0, 1, count), along(line), line[:, k]) for k in (0, 1)], 1)


def at(line, s):
    return np.stack([np.interp(s, np.linspace(0, 1, len(line)), line[:, k]) for k in range(line.shape[1])], -1)


def follow(x, tri, handles, shift, centre):
    """Smoothest movement of the skin round an eye that takes the handles along and ends REACH mm outside them."""
    far = np.linalg.norm(x - centre, axis=1)
    part = np.nonzero(far < 45)[0]
    number = np.full(len(x), -1)
    number[part] = np.arange(len(part))
    t = number[tri]
    t = t[(t >= 0).all(1)]
    e = np.unique(np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1), axis=0)
    e = e[e[:, 0] != e[:, 1]]
    w = np.ones(len(e))
    n = len(part)
    a = sparse.coo_matrix((np.r_[w, w], (np.r_[e[:, 0], e[:, 1]], np.r_[e[:, 1], e[:, 0]])), (n, n)).tocsr()
    lap = sparse.diags(np.asarray(a.sum(1)).ravel()) - a
    distance, _ = cKDTree(x[handles]).query(x[part])
    fixed = distance > REACH
    keep = sparse.diags(1e3 * fixed.astype(float))
    hold = np.zeros(n)
    hold[number[handles]] = 1e2
    b = np.zeros((n, 3))
    b[number[handles]] = 1e2 * shift
    move = splu((lap @ lap + 1e-3 * lap + keep + sparse.diags(hold)).tocsc()).solve(b)
    return part, move


def lining(x, tri, ring, centre):
    """Vertices on the inner side of the lids, behind the wet edges, and their distance to that edge."""
    near = np.linalg.norm(x - centre, axis=1) < 30
    d, _ = nearest_on(np.concatenate([ring, ring[:1]]), x)
    wall = d < 0.3
    e = np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]])
    e = e[(near & ~wall)[e].all(1)]
    _, part = sparse.csgraph.connected_components(sparse.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), (len(x), len(x))), directed=False)
    skin = np.argmax(np.where(near, np.linalg.norm(x - centre, axis=1), 0))
    inner = near & ~wall & (part != part[skin])
    return np.nonzero(inner)[0], d[inner]


def untangled(x, old, tri, near, free, rounds=60):
    """Relaxes vertices whose triangles turned over on the way from `old` to `x`. near: where to look, free: vertices that may move."""
    t = tri[near[tri].any(1)]
    normal = lambda q: np.cross(q[t[:, 1]] - q[t[:, 0]], q[t[:, 2]] - q[t[:, 0]])  # noqa: E731
    unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-12)  # noqa: E731
    e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]])
    e = np.concatenate([e, e[:, ::-1]])
    mean = sparse.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), (len(x), len(x))).tocsr()
    mean = sparse.diags(1 / np.maximum(np.asarray(mean.sum(1)).ravel(), 1)) @ mean
    wide = np.zeros_like(x)
    for k in range(3):
        np.add.at(wide, t[:, k], normal(old))
    for _ in range(3):
        wide = mean @ wide
    way, x, first = unit(unit(wide)[t].mean(1)), x.copy(), None
    for _ in range(rounds):
        bad = (unit(normal(x)) * way).sum(1) < 0.25
        first = bad.sum() if first is None else first
        sick = np.zeros(len(x))
        sick[t[bad]] = 1
        sick = np.minimum(1, sick + 0.5 * (mean @ sick > 0)) * free
        if not sick.any():
            break
        x += 0.6 * sick[:, None] * (mean @ x - x)
    print("turned triangles: %d -> %d" % (first, bad.sum()))
    return x


def relaxed(x, tri, weight, rounds=12):
    """Smooths the skin with a weight per vertex."""
    e = np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]])
    e = e[(weight[e] > 0).any(1)]
    e = np.concatenate([e, e[:, ::-1]])
    mean = sparse.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), (len(x), len(x))).tocsr()
    mean = sparse.diags(1 / np.maximum(np.asarray(mean.sum(1)).ravel(), 1)) @ mean
    for _ in range(rounds):
        x = x + 0.6 * weight[:, None] * (mean @ x - x)
    return x


def nearest_on(line, p):
    """Distance and position (index with fraction) of points on a line."""
    fine = np.linspace(0, len(line) - 1, 12 * len(line))
    q = np.stack([np.interp(fine, np.arange(len(line)), line[:, k]) for k in range(3)], 1)
    d, i = cKDTree(q).query(p)
    return d, fine[i]


def edges(x, tri, grid, back, centre, marks, side, camera):
    """New places of both edges of both lids as handles for `follow`."""
    handles, shifts = [], []
    wet = halves(back, grid[1][0, 0], 0.5 * (grid[0][-1, 0] + grid[1][-1, 0]))
    for lid, ids in enumerate((UPPER, LOWER)):
        line = contour(marks[list(ids[side])][::-1])  # inner corner first, like the columns
        front_edge = grid[lid][:, 0]
        for which, old in enumerate((front_edge, wet[lid])):
            s = along(old)
            px = at(line, s)
            corner = CORNERS[0] + (CORNERS[1] - CORNERS[0]) * s
            bow = 0.4 + 0.6 * np.minimum(1, 6 * np.minimum(s, 1 - s))  # the margins get thinner towards the corners
            if lid == 1 and which == 0:
                px = px + np.array([0, MARGIN * camera.front.px_per_mm]) * bow[:, None]
            if lid == 0 and which == 1:
                px = px - np.array([0, 0.25 * camera.front.px_per_mm]) * bow[:, None]
            radius = BALL + FILM + bow * (1 - which) * (UPPER_LID if lid == 0 else LOWER_LID)
            new = camera.on_ball(px, radius, corner + (1 - which) * 0.5)
            d, i = nearest_on(old, x)
            near = np.nonzero(d < 0.5)[0]
            handles.append(near)
            shifts.append(np.stack([np.interp(i[near], np.arange(len(old)), (new - old)[:, k]) for k in range(3)], 1))
    handles, shifts = np.concatenate(handles), np.concatenate(shifts)
    u, where = np.unique(handles, return_inverse=True)
    count = np.bincount(where)
    return u, np.stack([np.bincount(where, shifts[:, k]) / count for k in range(3)], 1)


def fold_line(image, line, px_per_mm):
    """Height (mm in the picture) of the fold over the contour at even steps from the inner to the outer corner, and the picture of it."""
    Y = np.arange(1.0, 7.0, 0.1)
    step = 0.5 * px_per_mm
    length = np.linalg.norm(np.diff(line, axis=0), axis=1).sum()
    X = np.arange(0, length / step)
    s = X * step / length
    p = at(line, s)
    slope = np.gradient(np.stack([ndimage.gaussian_filter1d(line[:, k], 25, mode="nearest") for k in (0, 1)], 1), axis=0)
    slope = at(slope, s)
    up = np.stack([slope[:, 1], -slope[:, 0]], 1) / np.linalg.norm(slope, axis=1, keepdims=True)
    up *= np.where(up[:, 1:] > 0, -1, 1)
    px = p[None] + Y[:, None, None] * px_per_mm * up[None]
    lum = ndimage.map_coordinates(image, [px[..., 1] - 0.5, px[..., 0] - 0.5], order=1)
    height, found = dark_line(lum, (s > 0.12) & (s < 0.93), Y, X)
    first, last = np.nonzero(found)[0][[0, -1]]
    height = ndimage.gaussian_filter1d(height, 2.5, mode="nearest")
    return s, height, up, (s[first], s[last]), lum


def rebuilt(grid, s_fold, height, up, ends, camera):
    """Lid rows from the edge to ABOVE mm over the fold: places T (columns, steps), old rows, share of the new ones, fold length."""
    columns, steps = len(grid), 97
    s = along(grid[:, 0])
    px, depth = camera.to(grid)
    scale = camera.front.px_per_mm
    share = np.clip((s - 0.03) / 0.10, 0, 1) * np.clip((0.95 - s) / 0.14, 0, 1)
    share = share * share * (3 - 2 * share)
    deep = np.clip((s - ends[0] + 0.04) / 0.20, 0, 1) * np.clip((min(ends[1], 0.9) - s) / 0.20, 0, 1)
    new, old, length, whole = (np.zeros((columns, steps, 3)), np.zeros((columns, steps, 3)), np.zeros(columns), np.zeros(columns))
    h = np.interp(s, s_fold, height)
    u = np.stack([np.interp(s, s_fold, up[:, k]) for k in (0, 1)], 1)
    for c in range(columns):
        row = np.linalg.norm(np.diff(grid[c], axis=0), axis=1)
        way = np.r_[0, np.cumsum(row)]
        over = (px[c] - px[c, 0]) @ u[c] / scale
        reached = np.maximum.accumulate(over)
        last = np.interp(h[c] + ABOVE, reached + 1e-6 * np.arange(len(reached)), way)
        old[c] = np.stack([np.interp(np.linspace(0, last, steps), way, grid[c, :, k]) for k in range(3)], 1)
        end_px, end_depth = camera.to(old[c, -1:])
        end_px2, end_depth2 = camera.to(old[c, -7:-6])
        rise = (end_depth[0] - end_depth2[0]) / max((end_px[0] - end_px2[0]) @ u[c] / scale, 0.15)
        start = px[c, 0]
        foot = camera.on_ball((start + u[c] * h[c] * scale)[None], BALL + FILM + UPPER_LID + SKIN, 5.0)
        z1 = camera.to(foot)[1][0]
        z0, z3, top = depth[c, 0], end_depth[0], (end_px[0] - start) @ u[c] / scale
        step = STEP * deep[c]
        # Height over the edge and depth of the corner points of the profile.
        strip = np.linspace(0, 1, 40)[:, None] * [h[c], z1 - z0] + [0, z0] + np.sin(np.pi * np.linspace(0, 1, 40))[:, None] * [0, 0.25]
        t = np.linspace(0, 1, 60)[1:, None]
        a, d = np.array([h[c], z1]), np.array([top, z3])
        b = a + [-HANG * deep[c], step * 1.5]
        e = d - np.array([1, np.clip(rise, -1.5, 1.5)]) * 0.45 * (top - h[c])
        skin = (1 - t) ** 3 * a + 3 * t * (1 - t) ** 2 * b + 3 * t * t * (1 - t) * e + t ** 3 * d
        profile = np.concatenate([strip, skin])
        arc = np.r_[0, np.cumsum(np.linalg.norm(np.diff(profile, axis=0), axis=1))]
        q = np.linspace(0, arc[-1], steps)
        flat = np.stack([np.interp(q, arc, profile[:, k]) for k in (0, 1)], 1)
        aside = (end_px[0] - start) - u[c] * ((end_px[0] - start) @ u[c])
        place = start + flat[:, :1] * scale * u[c] + aside * (np.clip(flat[:, :1] / max(top, 1e-3), 0, 1) ** 1.5)
        new[c] = camera.back(place, flat[:, 1])
        length[c], whole[c] = arc[39], arc[-1]
    new = ndimage.gaussian_filter1d(new, 1.2, axis=0, mode="nearest")
    return new, old, share, length


def refold(x, weld, table, lid, grid, parts):
    """Moves the vertices of a lid from the old rows to the new ones."""
    new, old, share, _ = parts
    mine = np.nonzero(table[:, 2] == lid)[0]
    c, s = table[mine, 0], table[mine, 1]
    way = np.concatenate([np.zeros((73, 1)), np.cumsum(np.linalg.norm(np.diff(grid, axis=1), axis=2), 1)], 1)
    take = lambda a, i, j: ndimage.map_coordinates(a, [i, j], order=1, mode="nearest")  # noqa: E731
    arc = take(way, c, np.clip(2 * s, 0, 24))
    last = np.linalg.norm(np.diff(old, axis=1), axis=2).sum(1)
    q = arc / np.maximum(take(last[:, None], c, 0 * c), 1e-3)
    inside = (s > 0) & (q < 1)
    j = np.clip(q, 0, 1) * (new.shape[1] - 1)
    shift = np.stack([take(new[..., k] - old[..., k], c, j) for k in range(3)], 1) * (take(share[:, None], c, 0 * c) * inside)[:, None]
    # Remains of the old crease beside the sampled rows go too.
    v = weld[mine]
    flat = np.stack([take(old[..., k], c, j) for k in range(3)], 1)
    rest = (x[v] - flat) * inside[:, None]
    shift -= 0.8 * rest * take(share[:, None], c, 0 * c)[:, None]
    out = x.copy()
    out[v] = x[v] + shift
    return out


def main(pool, person, source, human_pool, refined, layout, views, task, out, out_settings, debug=None):
    P, H, d, u = yrnb.read(pool), yrnb.read(person), dict(np.load(refined)), np.load(layout)
    _, uv, tri, weld = surface(P, H, welded=True)
    front = Front(d, u, views)
    x = front.frame[2] * d["x"].astype(float) @ u["turn"].T + u["move"]  # this head; the packed person only lends the layout
    xv = x[weld]
    picture = np.asarray(Image.open(front.image).convert("RGB"))
    marks, _ = landmarks(detector(task), picture)
    grey = ndimage.gaussian_filter(np.asarray(Image.fromarray(picture).convert("L")).astype(float) / 255, 0.08 * front.px_per_mm)
    centres = front.frame[2] * d["eyes"][:, :3].astype(float) @ u["turn"].T + u["move"]
    centres = centres[np.argsort(-centres[:, 0])]
    back = wet_edges(Nobody(human_pool, source), Chart(uv, tri), xv, tri)
    coarse = H["lid_patch_coarse"]
    table = np.full((len(xv), 3), -1.0)
    table[coarse[:, 0], :2] = np.ascontiguousarray(coarse[:, 1:2]).view(np.float16).reshape(-1, 2)
    table[coarse[:, 0], 2] = coarse[:, 2]
    start, fold, shown = x.copy(), {}, []
    for side in (0, 1):
        camera = Camera(front, centres[side])
        grid = nodes(x[weld], tri, H)[2 * side:2 * side + 2]
        handles, shift = edges(x, weld[tri], grid, back[side], centres[side], marks, side, camera)
        part, move = follow(x, weld[tri], handles, shift, centres[side])
        inner, deep = lining(x, weld[tri], back[side], centres[side])
        x[part] += move
        x[inner] += np.minimum(0.6 * deep, LINING)[:, None] * camera.behind
        grid = nodes(x[weld], tri, H)[2 * side:2 * side + 2]
        line = contour(marks[list(UPPER[side])][::-1])
        s, height, up, ends, lum = fold_line(grey, line, front.px_per_mm)
        parts = rebuilt(grid[0], s, height, up, ends, camera)
        x = refold(x, weld, table, 2 * side, grid[0], parts)
        lid = np.zeros(len(x), bool)  # the folded part of the upper lid stays as it is
        lid[weld[(table[:, 2] == 2 * side) & (table[:, 1] > 0.5) & (np.interp(table[:, 0], np.arange(73), parts[2]) > 0.35)]] = True
        x = untangled(x, start, weld[tri], np.linalg.norm(x - centres[side], axis=1) < 24, ~lid)
        share = np.interp(table[:, 0], np.arange(73), parts[2])
        rows = np.clip(table[:, 1] - 0.5, 0, 1) * np.clip(0.5 * (14 - table[:, 1]), 0, 1)
        soft = np.zeros(len(x))  # where the fold runs out, and the lower lid under its margin
        soft[weld] = np.where(table[:, 2] == 2 * side, 4 * share * (1 - share) * rows, np.where(table[:, 2] == 2 * side + 1, 0.3 * rows, 0))
        x = relaxed(x, weld[tri], soft)
        edge = grid[0][:, 0]
        way = np.r_[0, np.cumsum(np.linalg.norm(np.diff(edge, axis=0), axis=1))]
        fold["LR"[side]] = np.interp(FOLD_X, way - way[MIDDLE], parts[3])
        print("%s eye: edges moved %.2f mm (largest %.2f), fold %.1f mm over the edge in the picture, seen from %.2f to %.2f of the lid" % (
            ("left", "right")[side], np.linalg.norm(shift, axis=1).mean(), np.linalg.norm(shift, axis=1).max(), np.interp(0.5, s, height), *ends))
        show = np.repeat((lum / lum.max())[::-1, :, None], 3, 2)
        line_at = len(lum) - 1 - np.clip(np.round((height - 1) / 0.1), 0, len(lum) - 1).astype(int)
        mark = show.copy()
        mark[line_at, np.arange(len(s))] = [1, 0, 0]
        shown.append(np.concatenate([show, mark], 1)[:, :130])
    print("vertices moved: %d, largest %.2f mm" % ((np.linalg.norm(x - start, axis=1) > 0.05).sum(), np.linalg.norm(x - start, axis=1).max()))
    move, turn, k = front.frame
    d["x"] = (d["x"] + (x - start) @ turn / k).astype(np.float32)
    np.savez(out, **d)
    words = H["person_settings"].reshape(-1).copy()
    heights = np.r_[fold["R"], fold["L"]].astype(np.float32)
    words[FIRST:FIRST + 16] = heights.view(np.uint32)
    words[FIRST + 16:FIRST + 28] = np.array(LOOK, np.float32).reshape(-1).view(np.uint32)
    print("fold heights", heights.round(2).tolist())
    np.savez(out_settings, person_settings=words.reshape(-1, 4))
    if debug:
        wide = max(a.shape[1] for a in shown)
        a = np.concatenate([np.pad(a, ((0, 0), (0, wide - a.shape[1]), (0, 0))) for a in shown])
        Image.fromarray((a * 255).astype("u1")).resize((a.shape[1] * 8, a.shape[0] * 6), 0).save(debug)


if __name__ == "__main__":
    main(*sys.argv[1:])
