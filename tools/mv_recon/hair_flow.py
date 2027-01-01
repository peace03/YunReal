"""Short straight hair: strands that follow the flow around them and end in small tufts.

usage: python -I hair_flow.py <pool .yhpool> <packed person .yhuman> <strand columns .npz> <out .npz>
<strand columns .npz>: output of brow_strands.py (or an empty file name ""); its columns are passed on.
The strands were made for another head of hair: each bends sideways on a radius of its own (25 to 40 mm over a length of 10 mm) and
points where it likes, which reads as felt. Three rules, all measured against the neighbours on the scalp, none against a picture:
1. The direction is the mean of the strands within FLOW mm plus a little of its own.
2. The sideways bend goes, the bend towards the scalp is halved.
3. The tips of a tuft (strands whose nearest tuft centre is the same) lean towards the tip of its middle strand.
"""
import os
import sys

import numpy as np
from scipy import sparse
from scipy.spatial import cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import yrnb  # noqa: E402
from eye_parts import surface  # noqa: E402
from strand_roots import HAIR, LASHES, Roots, cross_normals, flat, grown, halves, planted, to_halves  # noqa: E402

# Design values: reach of the flow (mm), own share of the direction, what stays of both bends, tuft spacing (mm), how far the tips
# close up, length factor of the long hair (over LONG mm) and what stays of its angle against the skin,
# largest turn of a strand from root to tip (rad).
FLOW, OWN, BEND, SIDE, TUFT, CLOSE, LONG, LENGTH, LIE, TURN = 5.0, 0.22, 0.5, 0.2, 2.6, 0.55, 6.5, 1.35, 0.8, 0.5
LASH = (1.15, 1.45)  # length and thickness of the upper lashes: the source has few and thin ones, these stand closer together


def smooth_flow(place, h, n, reach):
    tree = cKDTree(place)
    near = tree.sparse_distance_matrix(tree, reach, output_type="coo_matrix") if len(place) < 2000 else None
    if near is None:  # a coarse net of points is enough for a smooth field
        keys = np.unique(np.floor(place / (0.4 * reach)).astype(int), axis=0, return_index=True)[1]
        knots = place[keys]
        d, i = cKDTree(place).query(knots, k=160, distance_upper_bound=reach, workers=-1)
        ok = np.isfinite(d)
        w = np.where(ok, np.exp(-0.5 * (np.where(ok, d, 0) / (0.5 * reach)) ** 2), 0)
        mean = (h[np.where(ok, i, 0)] * w[..., None]).sum(1) / w.sum(1)[:, None]
        d, i = cKDTree(knots).query(place, k=8, workers=-1)
        w = np.exp(-0.5 * (d / (0.4 * reach)) ** 2)
        return flat((mean[i] * w[..., None]).sum(1) / w.sum(1)[:, None], n)
    w = sparse.coo_matrix((np.exp(-0.5 * (near.data / (0.5 * reach)) ** 2), (near.row, near.col)), near.shape).tocsr()
    return flat(w @ h, n)


def tufts(place, spacing, rng):
    """Index of the middle strand for every strand: centres at least `spacing` apart, taken in random order."""
    order, tree = rng.permutation(len(place)), cKDTree(place)
    free, centres = np.ones(len(place), bool), []
    for s in order:
        if free[s]:
            centres.append(s)
            free[tree.query_ball_point(place[s], spacing)] = False
    centres = np.array(centres)
    return centres[cKDTree(place[centres]).query(place, workers=-1)[1]]


def main(pool, person, columns, out):
    P, H = yrnb.read(pool), yrnb.read(person)
    new = {}
    if columns:
        with np.load(columns) as z:
            new = {k: z[k] for k in z.files}
    col = lambda n: new.get(n, H[n])  # noqa: E731
    xv, _, tri, weld = surface(P, H, welded=True)
    kind = (col("strand_kind")[:, 0] & 255).astype(int)
    w = col("strand_barycentric").astype(float) / 65535
    roots = Roots(xv, cross_normals(xv, tri, weld), tri, col("strand_triangle")[:, 0].astype(int), w)
    angle, curve, area = halves(col("strand_angle")), halves(col("strand_curve")), halves(col("strand_area"))
    extent = halves(col("strand_extent"))
    h, start, bend, te = grown(roots, kind, col("strand_direction"), angle, curve, area[:, 0])
    hair = np.nonzero(kind == HAIR)[0]
    place, n, own = roots.place[hair], roots.n[hair], h[hair]
    flow = smooth_flow(place, own, n, FLOW)
    length = extent[hair, 0]
    grow = np.clip((length - LONG + 1.5) / 3.0, 0, 1)
    length = length * (1 + (LENGTH - 1) * grow)
    way = flat(flow + OWN * own, n)
    middle = tufts(place, TUFT, np.random.default_rng(7))
    lie = te[hair] * (1 - (1 - LIE) * grow)
    lie = 0.5 * lie + 0.5 * lie[middle]  # strands of a tuft rise together
    tip = place + way * (length * np.cos(lie))[:, None]
    goal = place[middle] + way[middle] * (length * np.cos(lie))[:, None]
    lean = CLOSE * np.clip(length / 8, 0.3, 1)[:, None]
    way = flat(tip + lean * (goal - tip) - place, n)
    turned = np.degrees(np.arccos(np.clip((own * way).sum(1), -1, 1)))
    before = np.degrees(np.arccos(np.clip((own * flow).sum(1), -1, 1)))
    print("hair strands %d, tufts %d; off the flow before: median %.1f, 90 %% %.1f deg; turned by median %.1f deg" % (
        len(hair), len(np.unique(middle)), np.median(before), np.quantile(before, 0.9), np.median(turned)))
    h[hair], te = way, te.copy()
    te[hair] = lie
    curve[hair] *= [BEND, SIDE]
    turn = np.linalg.norm(curve[hair], axis=1) * 1e-3 * length  # of the tip against the root, rad
    curve[hair] *= np.minimum(1, TURN / np.maximum(turn, 1e-6))[:, None]
    extent[hair, 0] = length
    extent[kind == LASHES[0]] *= LASH
    start = np.cos(te)[:, None] * h + np.sin(te)[:, None] * roots.n
    d, a, c = planted(roots, kind, h, start, bend, te, angle, curve, area[:, 0])
    for name, value in (("strand_direction", d), ("strand_angle", a), ("strand_curve", c), ("strand_extent", to_halves(extent))):
        keep = col(name).copy()
        keep[hair] = value[hair]
        if name == "strand_extent":
            keep = value.astype(keep.dtype)
        new[name] = keep
    np.savez(out, **new)


if __name__ == "__main__":
    main(*sys.argv[1:])
