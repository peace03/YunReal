"""Moves the eyebrow hairs that do not grow on the eyebrows of the front portrait to where the portrait shows hair.

usage: python -I brow_strands.py <pool .yhpool> <packed person .yhuman> <refined .npz> <uv .npz> <views .json> <out .npz> [debug .png]
The strands were grown on another head shape: carried over, their edge no longer follows the eyebrows of the person. Every root is
projected into the front portrait; the share of hair there (how much darker than the skin around) is the chance to stay. The others
are planted again on dark places of the eyebrows and take direction, length and curl from a neighbour.
Output: the strand columns for pack_gnm.py --hair. Local tool, reads the portrait only.
"""
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import yrnb  # noqa: E402
from eye_parts import surface  # noqa: E402
from review_views import rotation  # noqa: E402
from strand_roots import Roots, cross_normals, moved  # noqa: E402

BROW = 2  # strand kind
FULL = 0.7  # planted hairs per hair that stayed, at most


def darkness(path, points_px, px_per_mm):
    """0 skin .. 1 dense hair, from the luminance against the skin around."""
    im = np.asarray(Image.open(path).convert("L")).astype(float) / 255
    y0, x0 = np.floor(points_px.min(0)[::-1] - 25 * px_per_mm).astype(int)
    y1, x1 = np.ceil(points_px.max(0)[::-1] + 25 * px_per_mm).astype(int)
    y0, x0 = max(y0, 0), max(x0, 0)
    a = ndimage.gaussian_filter(im[y0:y1, x0:x1], 0.35 * px_per_mm)
    skin = ndimage.percentile_filter(a[::2, ::2], 80, size=round(12 * px_per_mm / 2))
    skin = np.kron(skin, np.ones((2, 2)))[:a.shape[0], :a.shape[1]]
    return np.clip((skin - a) / skin / 0.45, 0, 1), np.array([x0, y0])


class Front:
    """Projection of the finished head (mm, frame of the renderer) into the front portrait."""

    def __init__(self, refined, layout, views):
        self.cam = refined["cams"][0].astype(float)
        self.image = next(v for v in json.load(open(views, encoding="utf-8"))["views"] if v["name"] == str(refined["names"][0]))["image"]
        self.size = np.array(Image.open(self.image).size)
        self.f = 3.54 * self.size[1] * np.exp(self.cam[6])
        self.turn = np.diag([1.0, -1, -1]) @ rotation(self.cam[:3])
        self.frame = layout["move"], layout["turn"], 1e3 * float(layout["scale"])
        self.px_per_mm = self.f * 1e-3 / self.cam[5]

    def picture(self, q):
        move, turn, k = self.frame
        q = (q - move) @ turn / k @ self.turn.T + self.cam[3:6]
        return self.f * q[..., :2] / q[..., 2:] + self.size / 2


def same_place(x):
    """Number of the first vertex at the place of every vertex."""
    _, first, number = np.unique(np.round(x, 5), axis=0, return_index=True, return_inverse=True)
    return first[number.reshape(-1)]


def main(pool, person, refined, layout, views, out, debug=None):
    p, d, u = yrnb.read(person), np.load(refined), np.load(layout)
    x, _, t = surface(yrnb.read(pool), p)
    kind = p["strand_kind"][:, 0] & 255
    b = p["strand_barycentric"].astype(float) / 65535
    root = (x[t[p["strand_triangle"].reshape(-1).astype(int)]] * np.c_[1 - b.sum(1), b][..., None]).sum(1)
    brow = np.nonzero(kind == BROW)[0]
    front = Front(d, u, views)
    picture = front.picture
    eyes = 1e3 * float(u["scale"]) * d["eyes"][:, :3] @ u["turn"].T + u["move"]
    lid = eyes[:, 1].mean() + 10.5  # mm; hairs below grew in the fold of the lid
    at = picture(root[brow])
    dark, corner = darkness(front.image, at, front.px_per_mm)
    look = lambda a: ndimage.map_coordinates(dark, (a - corner - 0.5).T[::-1], order=1, mode="nearest")  # noqa: E731
    rng = np.random.default_rng(29)
    stay = (rng.random(len(brow)) < np.clip((look(at) - 0.12) / 0.30, 0, 1)) & (root[brow, 1] > lid)
    keep = np.ones(len(kind), bool)
    keep[brow[~stay]] = False
    # New places: skin near a hair that stayed, as dark as hair in the portrait.
    c, good = x[t].mean(1), root[brow[stay]]
    near = np.nonzero((np.abs(c[:, 1] - good[:, 1].mean()) < 15) & (c[:, 2] > good[:, 2].min() - 5))[0]
    near = near[cKDTree(good).query(c[near])[0] < 3.5]
    area = np.linalg.norm(np.cross(x[t[near, 1]] - x[t[near, 0]], x[t[near, 2]] - x[t[near, 0]]), axis=1)
    weight = area * np.clip((look(picture(c[near])) - 0.25) / 0.5, 0, 1) * (c[near, 1] > lid)
    # Even cover: places that already have hair count less.
    weight /= 1 + np.array([len(i) for i in cKDTree(good).query_ball_point(c[near], 1.2)])
    count = min(int((~stay).sum()), int(FULL * (stay.sum() / 1.0)))
    tri = near[rng.choice(len(near), count, p=weight / weight.sum())]
    w = rng.dirichlet(np.ones(3), count)
    place = (x[t[tri]] * w[..., None]).sum(1)
    donor = cKDTree(good).query(place, k=4)[1][np.arange(count), rng.integers(0, 4, count)]
    first = np.nonzero(kind == BROW)[0][0]
    out_cols = {}
    parents = brow[stay][donor]
    # The new hair grows as its neighbour does, on a triangle of its own.
    n = cross_normals(x, t, same_place(x))
    turned = moved({k: v[parents] for k, v in p.items() if k.startswith("strand_")},
                   Roots(x, n, t, p["strand_triangle"].reshape(-1).astype(int)[parents], b[parents]), Roots(x, n, t, tri, w[:, 1:]))
    for k, v in p.items():
        if not k.startswith("strand_"):
            continue
        new = v[parents].copy()
        if k == "strand_triangle":
            new[:, 0] = tri
        elif k == "strand_barycentric":
            new = np.round(w[:, 1:] * 65535).astype(v.dtype)
        elif k in turned:
            new = turned[k]
        cut = keep[:first].sum()
        kept = v[keep]
        out_cols[k] = np.concatenate([kept[:cut], new, kept[cut:]])
    print("eyebrow hairs %d: %d stayed, %d planted again" % (len(brow), stay.sum(), count))
    np.savez(out, **out_cols)
    at, hue = np.concatenate([at, picture(place)]), np.concatenate([np.where(stay[:, None], [0, 1, 0], [1, 0, 0]), np.tile([0.2, 0.5, 1], (count, 1))])
    if debug:
        show = np.stack([dark] * 3, -1)
        r = np.round(at - corner - 0.5).astype(int)
        ok = (r >= 0).all(1) & (r[:, 0] < show.shape[1]) & (r[:, 1] < show.shape[0])
        show[r[ok, 1], r[ok, 0]] = hue[ok]
        Image.fromarray((show * 255).astype("u1")).resize((show.shape[1] * 3, show.shape[0] * 3), 0).save(debug)


if __name__ == "__main__":
    main(*sys.argv[1:])
