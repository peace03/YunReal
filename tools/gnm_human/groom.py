"""Grows the hair of a person from parameters: hairstyle, eyebrows and stubble as new strand columns, and the matching
shade of the hair on the scalp. Only the lashes of the source person are kept.

usage: python -P groom.py <gnm_head.npz> <work dir> <gnm_pool.yhpool> <packed person .yhuman> <preset .json> <out .npz>

Coordinates below are millimetres from the middle between the eyes, +y up, +z out of the face.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import numpy as np
from scipy import ndimage
from scipy.spatial import cKDTree

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import pack_gnm  # noqa: E402
import strand_roots  # noqa: E402
import yrnb  # noqa: E402

HAIR, BEARD, BROW, LASHES = 0, 1, 2, (3, 4)
AXIS_Z = -80.0  # vertical axis through the head
# Hairline: height over the azimuth round that axis (degrees, 0 = front).
HAIRLINE = {
    "female": ([0, 20, 35, 48, 60, 72, 82, 95, 115, 135, 180], [65, 62, 52, 38, 18, -8, -4, 0, -36, -60, -72]),
    "male": ([0, 25, 38, 55, 68, 80, 95, 115, 135, 180], [61, 63, 67, 44, 12, -14, 2, -34, -55, -66]),
}
BROWS = {"right": ([70, 63, 105, 66, 107], [46, 53, 52, 65, 55]), "left": ([300, 293, 334, 296, 336], [276, 283, 282, 295, 285])}
rng = np.random.default_rng()


def unit(v):
    return strand_roots.unit(v)


class Head:
    """The subdivided skin as the renderer indexes it."""

    def __init__(self, model, work, pool):
        t = pack_gnm.Target(model, work / "uv.npz")
        p = yrnb.read(pool)
        t.set_diagonals(np.unpackbits(p["quad_diagonals"].reshape(-1), bitorder="little")[: len(t.quads)])
        d = np.load(work / "refined.npz")
        self.t = t
        self.eye = np.array(list(json.loads((work / "eyes.json").read_text(encoding="utf-8")).values())).mean(0)
        self.x = 1e3 * t.place(d["x"].astype(float))[t.weld] - self.eye  # indexed like uv vertices
        self.x0 = 1e3 * t.place(d["x0"].astype(float))
        self.tri = t.triangles
        self.n = strand_roots.cross_normals(self.x, self.tri, t.weld)
        c = self.x[self.tri]
        self.centre = c.mean(1)
        self.area = 0.5 * np.linalg.norm(np.cross(c[:, 1] - c[:, 0], c[:, 2] - c[:, 0]), axis=1)
        self.tree = cKDTree(self.x)

    def group(self, name):
        """Triangles of a vertex group of GNM Head."""
        v = self.t.head.groups[name][self.t.head.skin_ids].astype(float)[:, None]
        for level in self.t.shape:
            v = level.carry(v)
        return (v[:, 0] > 0.5)[self.t.weld][self.tri].any(1)

    def scalp(self, points, sex, ears):
        angle = np.degrees(np.abs(np.arctan2(points[..., 0], points[..., 2] - AXIS_Z)))
        line = np.interp(angle, *HAIRLINE[sex])
        return (points[..., 1] > line) & ~ears

    def roots(self, weight, count):
        """`count` places on the triangles, chosen by area times `weight`: (triangle, weights of the second and third corner)."""
        p = self.area * weight
        tri = rng.choice(len(p), count, p=p / p.sum())
        a, b = rng.random((2, count))
        flip = a + b > 1
        return tri, np.c_[np.where(flip, 1 - a, a), np.where(flip, 1 - b, b)]


def columns(head, kind, tri, w, direction, lift, length, radius, bend, side, colour, points):
    """Strand columns from plain numbers: `direction` on the surface, `lift` (rad) against the skin, length (mm), radius (um),
    curvature towards the normal and sideways (1/m), pigment (eumelanin, pheomelanin)."""
    n = len(tri)
    roots = strand_roots.Roots(head.x, head.n, head.tri, tri, w)
    spacing = np.full(n, 1.59)
    half = strand_roots.to_halves
    kinds = np.full(n, kind, np.uint32)
    angle = np.zeros((n, 2))
    angle[:, 0] = lift - roots.bent_down(kinds, spacing)
    h = strand_roots.flat(direction, roots.n)
    a = roots.e1 - (roots.e1 * roots.n).sum(1, keepdims=True) * roots.n
    b = roots.e2 - (roots.e2 * roots.n).sum(1, keepdims=True) * roots.n
    area = (np.cross(a, b) * roots.n).sum(1)
    area = np.where(np.abs(area) < 1e-12, 1e-12, area)
    y = np.stack([(np.cross(h, b) * roots.n).sum(1) / area, (np.cross(a, h) * roots.n).sum(1) / area], 1)
    y /= np.maximum(np.abs(y).max(1, keepdims=True), 1e-12)
    pig = np.c_[colour[0] * rng.uniform(0.82, 1.18, n), np.full(n, colour[1])]
    u16 = lambda v: np.round(np.clip(v, 0, 1) * 65535).astype(np.uint16)  # noqa: E731
    return {
        "strand_triangle": tri.astype(np.uint32).reshape(-1, 1),
        "strand_barycentric": u16(w),
        "strand_direction": np.round(y * 32767).astype(np.int16).view(np.uint16),
        "strand_angle": half(angle),
        "strand_extent": half(np.c_[length, radius]),
        "strand_curve": half(np.c_[bend, side]),
        "strand_pigment": half(pig),
        "strand_kind": (kinds | np.broadcast_to(points, n).astype(np.uint32) << 8 | rng.integers(0, 65536, n).astype(np.uint32) << 16).view(np.uint16).reshape(-1, 2),
        "strand_form": np.zeros((n, 2), np.uint16),
        "strand_area": half(np.tile([1.59, 0.12], (n, 1))),
        "strand_rank": rng.integers(0, 65536, n).astype(np.uint32).reshape(-1, 1),
        "strand_tuft": half(np.zeros((n, 2))),
    }


def long_hair(head, style, sex, mask, colour):
    """A bob: combed away from a side parting, hanging along the head, cut at one height. Every strand takes the curvature that
    keeps it longest outside the head and off the face."""
    n = style["count"]
    tri, w = head.roots(mask, n)
    r = strand_roots.Roots(head.x, head.n, head.tri, tri, w)
    p, normal = r.place, r.n
    part = style["parting"]
    front = np.clip((p[:, 2] + 60) / 60, 0, 1) * np.clip((p[:, 1] - 45) / 30, 0, 1)
    sideways = np.where(p[:, 0] > part, 1.0, -1.0)
    flow = np.c_[sideways * (0.45 + 1.0 * front), -1.0 + 0.6 * front, -0.35 - 0.25 * front] + rng.normal(0, 0.07, (n, 3))
    h = strand_roots.flat(flow, normal)
    lift = rng.uniform(0.06, 0.2, n)
    start = np.cos(lift)[:, None] * h + np.sin(lift)[:, None] * normal
    up = -np.sin(lift)[:, None] * h + np.cos(lift)[:, None] * normal
    cut = style["cut"] + rng.normal(0, 3, n)
    reach = style["length"]
    s = np.linspace(0, reach, 48)[1:]
    best_len, best_k, best_score = np.zeros(n), np.zeros(n), np.full(n, -np.inf)
    for k in (5.0, 8.0, 11.0, 14.0, 18.0, 24.0):  # 1/m, towards the head
        kk = k * 1e-3
        # As the shader draws it: an arc up to where it points furthest down, then straight.
        hang = np.maximum(np.arctan2(up[:, 1], -start[:, 1]), 0) / kk
        a = kk * np.minimum(s[None], hang[:, None])
        T = np.cos(a)[..., None] * start[:, None] - np.sin(a)[..., None] * up[:, None]
        P = (p[:, None] + (np.sin(a) / kk)[..., None] * start[:, None] - ((1 - np.cos(a)) / kk)[..., None] * up[:, None]
             + np.clip(s[None] - hang[:, None], 0, None)[..., None] * T)
        _, near = head.tree.query(P.reshape(-1, 3), workers=-1)
        dist = ((P.reshape(-1, 3) - head.x[near]) * head.n[near]).sum(1).reshape(n, -1)
        face = (P[..., 2] > -38) & ((P[..., 0] / 62) ** 2 + ((P[..., 1] + 30) / 96) ** 2 < 1)
        stop = ((dist < -1.5) & (s > 8)[None]) | face | (P[..., 1] < cut[:, None])
        first = np.where(stop.any(1), stop.argmax(1), len(s))
        length = np.r_[0.0, s][first]
        inside = np.arange(len(s))[None] < first[:, None]
        away = (np.clip(dist, 0, None) * inside).sum(1) / np.maximum(inside.sum(1), 1)
        score = length - 4.0 * away
        better = score > best_score
        best_len[better], best_k[better], best_score[better] = length[better], k, score[better]
    length = np.maximum(best_len, 12) * rng.uniform(0.94, 1.0, n)
    points = np.clip(np.ceil(length / 7) + 2, 4, 40)
    return columns(head, HAIR, tri, w, h, lift, length, style["radius"] * rng.uniform(0.85, 1.15, n), -best_k * rng.uniform(0.92, 1.08, n),
                   rng.normal(0, 1.2, n), colour, points)


def short_hair(head, style, mask, colour):
    """A crop: longer on top and combed forwards and to one side, short and lying down on the sides."""
    n = style["count"]
    tri, w = head.roots(mask, n)
    p = (head.x[head.tri[tri]] * np.c_[1 - w.sum(1), w][..., None]).sum(1)
    top = np.clip((p[:, 1] - 45) / 40, 0, 1)
    flow = np.c_[0.5 * top + 0.08 * np.sign(p[:, 0]), -1.0 + 0.9 * top, -0.5 + 1.2 * top] + rng.normal(0, 0.12, (n, 3))
    length = (style["sides"] + (style["top"] - style["sides"]) * top) * rng.uniform(0.75, 1.15, n)
    lift = rng.uniform(0.12, 0.3, n) + 0.2 * top
    return columns(head, HAIR, tri, w, flow, lift, length, style["radius"] * rng.uniform(0.85, 1.15, n), rng.uniform(-30, -8, n),
                   rng.normal(0, 12, n), colour, np.clip(np.ceil(length / 5) + 2, 3, 8))


def eyebrows(head, style, marks, colour):
    rows = []
    for upper, lower in BROWS.values():
        a, b = marks[upper] - head.eye, marks[lower] - head.eye
        middle, half = (a + b) / 2, np.linalg.norm(a - b, axis=1) / 2
        order = np.argsort(np.abs(middle[:, 0]))  # from the nose outwards
        middle, half = middle[order], half[order] * style["width"]
        # Fine samples along the line of the brow, with its direction and half width.
        t = np.linspace(0, len(middle) - 1, 200)
        line = np.stack([np.interp(t, np.arange(len(middle)), middle[:, k]) for k in range(3)], 1)
        width = np.interp(t, np.arange(len(middle)), half) * np.clip(1.6 - 1.2 * t / t[-1], 0.45, 1.0)
        along = unit(np.gradient(line, axis=0))
        d, i = cKDTree(line).query(head.centre)
        weight = np.exp(-((d / np.maximum(width[i], 1.0)) ** 4)) * (head.centre[:, 2] > -30)
        tri, w = head.roots(weight, style["count"])
        p = (head.x[head.tri[tri]] * np.c_[1 - w.sum(1), w][..., None]).sum(1)
        _, i = cKDTree(line).query(p)
        inner = 1 - i / 199.0
        direction = along[i] + np.c_[np.zeros(len(i)), 0.45 * inner ** 3 - 0.15 * (1 - inner), np.zeros(len(i))] + rng.normal(0, 0.2, (len(i), 3))
        rows.append(columns(head, BROW, tri, w, direction, rng.uniform(0.08, 0.25, len(i)), style["length"] * rng.uniform(0.7, 1.2, len(i)),
                            style["radius"] * rng.uniform(0.8, 1.2, len(i)), rng.uniform(-45, -20, len(i)), rng.normal(0, 25, len(i)),
                            colour, 8))
    return rows


def stubble(head, style, colour):
    c = head.centre
    lips = head.group("upper_lip") | head.group("lower_lip") | head.group("mouth_sock")
    mouth = (np.abs(c[:, 0]) < 38) & (c[:, 1] < -54) & (c[:, 1] > -68)  # moustache
    jaw = (c[:, 1] < -82) & (c[:, 1] > -140) & (c[:, 2] > -55)
    cheek = (c[:, 1] <= -50) & (c[:, 1] >= -82) & (np.abs(c[:, 0]) > 40) & (c[:, 2] > -60)
    weight = (mouth * 1.0 + jaw * 0.8 + cheek * 0.35) * ~lips * ~head.group("nose_region")
    weight = weight * (head.n[:, 1][head.tri].mean(1) < 0.8)
    n = style["count"]
    tri, w = head.roots(weight, n)
    flow = np.tile([0.0, -1.0, 0.2], (n, 1)) + rng.normal(0, 0.25, (n, 3))
    return columns(head, BEARD, tri, w, flow, rng.uniform(0.5, 0.9, n), style["length"] * rng.uniform(0.6, 1.4, n),
                   style["radius"] * rng.uniform(0.8, 1.2, n), rng.uniform(-60, -20, n), rng.normal(0, 40, n), colour, 3)


def scalp_shade(head, sex, ears_box, source, strength):
    """`hair_shadow`: optical depth of the hair over the skin (layer 0) and the light left at the roots (layer 1)."""
    size = source.shape[1]
    t = head.t
    tri = np.concatenate([t.uv_quads[:, [0, 1, 2]], t.uv_quads[:, [0, 2, 3]]])
    centre = (np.stack(np.meshgrid(np.arange(size), np.arange(size)), -1).reshape(-1, 2) + 0.5) / size
    row, w, miss = pack_gnm.Chart(t.uv, tri)(centre)
    points = (head.x[tri[row]] * np.c_[1 - w.sum(1), w][..., None]).sum(1)
    ears = np.all((np.abs(points[:, [0]]) > ears_box[0]) & (points[:, [1]] < ears_box[1]) & (points[:, [1]] > ears_box[2])
                  & (points[:, [2]] > ears_box[3]) & (points[:, [2]] < ears_box[4]), axis=1)
    cover = (head.scalp(points, sex, ears) & (miss < 0.02)).reshape(size, size).astype(float)
    cover = ndimage.gaussian_filter(cover, 4)
    out = source.copy()
    out[0, ..., 0] = np.round(205 * strength * cover)
    out[0, ..., 1], out[0, ..., 2], out[0, ..., 3] = 153, 128, 128
    out[1, ..., :3] = np.round(255 * (1 - 0.25 * strength * cover))[..., None]
    out[1, ..., 3] = 0
    return out


def main(model, work, pool, person, preset, out):
    work = Path(work)
    preset = json.loads(Path(preset).read_text(encoding="utf-8"))
    global rng
    rng = np.random.default_rng(preset["seed"])
    head = Head(model, work, pool)
    sex, groom = preset["gender"], preset["groom"]
    ears = head.group("ears")
    mask = head.scalp(head.centre, sex, ears).astype(float)
    style = groom["hair"]
    colour = groom["colour"]
    hair = long_hair(head, style, sex, mask, colour) if style["style"] == "bob" else short_hair(head, style, mask, colour)
    lm = {k: np.array(v) for k, v in json.loads((HERE / "data/mp_gnm.json").read_text(encoding="utf-8")).items()}
    number = np.zeros(len(head.t.head.v), int)
    number[head.t.head.skin_ids] = np.arange(len(head.t.head.skin_ids))
    marks = (head.x0[number[lm["ids"]]] * lm["bary"][..., None]).sum(1)
    parts = [hair]
    if groom.get("beard"):
        parts.append(stubble(head, groom["beard"], groom["beard"]["colour"]))
    parts += eyebrows(head, groom["brow"], marks, groom["brow"]["colour"])
    # The lashes of the source stay, longer or thicker as the preset says; they must be one run of rows.
    old = yrnb.read(person)
    lash = np.isin(old["strand_kind"][:, 0] & 255, LASHES)
    kept = {k: v[lash].copy() for k, v in old.items() if k.startswith("strand_")}
    extent = strand_roots.halves(kept["strand_extent"]) * groom["lash"]
    kept["strand_extent"] = strand_roots.to_halves(extent)
    kept["strand_form"] = np.zeros_like(kept["strand_form"])
    kept["strand_rank"] = kept["strand_rank"] & np.array(0xFFFF, kept["strand_rank"].dtype)
    parts.append(kept)
    result = {name: np.concatenate([p[name].reshape(len(p[name]), -1) for p in parts]).astype(old[name].dtype)
              for name in parts[0]}
    ex = head.x[head.tri[ears]].reshape(-1, 3)
    box = (np.abs(ex[:, 0]).min(), ex[:, 1].max(), ex[:, 1].min(), ex[:, 2].min(), ex[:, 2].max())
    result["hair_shadow"] = scalp_shade(head, sex, box, old["hair_shadow"], style["shade"])
    kinds = result["strand_kind"][:, 0] & 255
    print("groom: strands per kind", np.bincount(kinds, minlength=5).tolist())
    np.savez(out, **result)


if __name__ == "__main__":
    main(*sys.argv[1:7])
