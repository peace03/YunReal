"""Height of the fold of the upper eyelids over the lid edge, read from the front portrait.

usage: python -I lid_fold.py <pool .yhpool> <packed person .yhuman> <refined .npz> <uv .npz> <views .json> <out .npz> [debug .png]
The renderer draws the fold as a line at 16 heights (mm along the skin, 4 mm apart, right eye first). The heights of the source person
were taken on another head shape, so they miss the crease of this one. The portrait is laid out in lid coordinates and the
dark line that crosses the lid at the least cost is taken. Output: `person_settings` for pack_gnm.py --settings."""
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import yrnb  # noqa: E402
from brow_strands import Front  # noqa: E402
from eye_parts import nodes, surface  # noqa: E402

FOLD_X = np.arange(-14, 15, 4)  # mm outwards from the middle of the eye
Y = np.arange(1.0, 9.0, 0.1)
X = np.arange(-14, 14.01, 0.5)
FIRST = 4 * 5 + 4 + 32  # words of person_settings before the heights


def main(pool, person, refined, layout, views, out, debug=None):
    p, d, u = yrnb.read(person), np.load(refined), np.load(layout)
    x, _, t = surface(yrnb.read(pool), p)
    grid = nodes(x, t, p)  # curve, column, step away from the edge
    # The shader measures from the lid edge in lid coordinates, which every vertex of the patch carries.
    table = np.full((len(x), 2), np.nan)
    c = p["lid_patch_coarse"]
    table[c[:, 0]] = np.ascontiguousarray(c[:, 1:2]).view(np.float16).reshape(-1, 2)
    n = p["lid_patch_nodes"]
    b = np.ascontiguousarray(n[:, 1]).view(np.uint16).reshape(-1, 2) / 65535
    heights_of = (table[t[n[:, 0]]][..., 1] * np.c_[1 - b.sum(1), b]).sum(1).reshape(4, 73, 25)
    fallback = np.nanmedian(heights_of, 1, keepdims=True)
    heights_of = np.maximum.accumulate(np.where(np.isfinite(heights_of), heights_of, fallback), 2) + 1e-6 * np.arange(25)
    eyes = 1e3 * float(u["scale"]) * d["eyes"][:, :3] @ u["turn"].T + u["move"]
    front = Front(d, u, views)
    im = np.asarray(Image.open(front.image).convert("L")).astype(float) / 255
    im = ndimage.gaussian_filter(im, 0.08 * front.px_per_mm)
    heights, shown = {}, []
    for number, lid in enumerate(grid):
        eye = eyes[np.abs(eyes[:, 0] - lid[..., 0].mean()).argmin()]
        if lid[36, -1, 1] < lid[36, 0, 1]:
            continue  # lower lid
        sign = np.sign(eye[0])
        way = heights_of[number]
        at = front.picture(lid)
        # Picture on a grid: X outwards along the lid edge, Y along the skin.
        rows = np.stack([[np.interp(Y, way[c], at[c, :, k]) for k in (0, 1)] for c in range(73)])
        along = sign * (lid[:, 0, 0] - eye[0])
        order = np.argsort(along)
        px = np.stack([[np.interp(X, along[order], rows[order, k, j]) for j in range(len(Y))] for k in (0, 1)])
        lum = ndimage.map_coordinates(im, px[::-1] - 0.5, order=1)
        # Depth of a dark line against the brighter skin within a millimetre on both sides; the lashes have the eye below them.
        calm = ndimage.gaussian_filter(lum, (1.0, 1.2))  # rows Y, columns X
        skin = np.median(calm[-20:])
        up = np.stack([np.r_[calm[k:], np.repeat(calm[-1:], k, 0)] for k in range(3, 13)]).max(0)
        down = np.stack([np.r_[np.repeat(calm[:1], k, 0), calm[:-k]] for k in range(3, 13)]).max(0)
        depth = np.clip(np.minimum(up, down) - calm, 0, None) / skin
        seen = (X > along.min() + 1.5) & (X < along.max() - 1.5)
        cost = -np.where(seen & (calm > 0.4 * skin), np.minimum(depth, 0.10), 0)
        total, back = cost[:, 0].copy(), []
        for i in range(1, len(X)):  # cheapest way across, at most 0.3 mm up or down per step
            steps = np.stack([np.roll(total, s) + 0.004 * s * s + 9.0 * ((np.arange(len(Y)) - s < 0) | (np.arange(len(Y)) - s >= len(Y))) for s in range(-3, 4)])
            k = steps.argmin(0)
            back.append(np.arange(len(Y)) - (k - 3))
            total = steps.min(0) + cost[:, i]
        path = [int(total.argmin())]
        for b in back[::-1]:
            path.append(int(b[path[-1]]))
        line = ndimage.gaussian_filter1d(Y[path[::-1]], 1.5, mode="nearest")
        found = seen & (depth[path[::-1], np.arange(len(X))] > 0.015)
        line = np.interp(X, X[found], line[found])
        heights["R" if sign < 0 else "L"] = np.interp(FOLD_X, X, line)
        show = np.repeat((lum / lum.max())[::-1, :, None], 3, 2)
        show = np.concatenate([show, show], 1)
        show[len(Y) - 1 - np.clip(np.round((line - Y[0]) / 0.1), 0, len(Y) - 1).astype(int), np.arange(len(X))] = [1, 0, 0]
        shown.append(show)
    fold = np.r_[heights["R"], heights["L"]].astype(np.float32)
    words = p["person_settings"].reshape(-1).copy()
    print("fold heights before", words[FIRST:FIRST + 16].view(np.float32).round(2).tolist())
    print("fold heights now   ", fold.round(2).tolist())
    words[FIRST:FIRST + 16] = fold.view(np.uint32)
    np.savez(out, person_settings=words.reshape(-1, 4))
    if debug:
        a = np.concatenate(shown)
        Image.fromarray((a * 255).astype("u1")).resize((a.shape[1] * 8, a.shape[0] * 5), 0).save(debug)


if __name__ == "__main__":
    main(*sys.argv[1:])
