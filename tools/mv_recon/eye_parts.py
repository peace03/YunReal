"""Eyeballs, lid curves, tear film, lid shelf and caruncle for the eyelids of a packed head.

usage: python -I eye_parts.py <pool .yhpool> <person .yhuman> <source person .yhuman> <human_pool.yhpool> <eyes .json> <kapak.ts of Nobody> <temporary folder> <out .npz> [gaze .npz]
<eyes .json>: {"left": [x, y, z], "right": [...]} centres in mm in the frame of the renderer, or {} to keep those of the source.
<gaze .npz>: centres and directions of the eyes from gaze.py; without it they keep the rotation they had on the source head.
Front edges of the lids are the first row of the sample lines of the lid patch; the wet inner edges come through the texture
place of the same ring of the source head. The meshes are made by the original functions (eye_parts.mjs, run with node).
"""
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "nobody_port")]
import gnm  # noqa: E402
import yrnb  # noqa: E402
from nobody_head import Nobody  # noqa: E402
from pack_gnm import Chart  # noqa: E402

COUNT = 96
CURVES = 48 + 4 * 14 + 64  # floats before the packed curves in struct EyeData
CORNERS = 948 + 2  # x of both corners in its last rows
# Design values: dark brown iris (the map of the source is a bright brown one), pupil radius in mm of a young adult in studio light.
PUPIL, IRIS_TINT = 2.1, (0.46, 0.43, 0.42)
IRIS_MM, IRIS_MORE, IRIS_SCALE = 5.9, 0.15, 954  # GZ_IR in eye.slang; largest enlargement (contact lenses, drawn faces); word of age.z


def surface(pool, person, welded=False):
    """Drawn vertices (mm), texture places and triangles of a head on the GNM control mesh; `welded`: also the shape vertex of each."""
    levels = int(pool["cage_levels"].reshape(-1)[0])
    q, uq = pool["cage_quads"].astype(int), pool["cage_uv_quads"].astype(int)
    x, uv = (pool["base_cage"] + person["control_offset"]).astype(float), pool["cage_uvs"].astype(float) / 65535
    a, b = gnm.cage.levels(len(x), q, {}, levels), gnm.cage.levels(len(uv), uq, {}, levels)
    for s, c in zip(a, b):
        x, uv = s.carry(x), c.carry(uv)
    x = 1e3 * (x + person["displacement"].view(np.int16) * float(person["displacement_scale"][0, 0]))
    weld = np.zeros(len(uv), int)
    weld[b[-1].fine_q.reshape(-1)] = a[-1].fine_q.reshape(-1)
    bits = np.unpackbits(pool["quad_diagonals"].reshape(-1), bitorder="little")[:len(b[-1].fine_q)]
    return (x[weld], uv, gnm.cage.triangles(b[-1].fine_q, bits)) + ((weld,) if welded else ())


def nodes(x, triangles, person):
    n = person["lid_patch_nodes"]
    b = np.ascontiguousarray(n[:, 1]).view(np.uint16).reshape(-1, 2) / 65535
    return (x[triangles[n[:, 0]]] * np.c_[1 - b.sum(1), b][..., None]).sum(1).reshape(4, 73, 25, 3)


def even(p, count=COUNT):
    """Points at equal steps along a line."""
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))]
    return np.stack([np.interp(np.linspace(0, s[-1], count), s, p[:, k]) for k in range(3)], 1)


def wet_edges(src, chart, x, tri):
    """Inner edges of the lid margins, left eye first: the texture places of the same rings of the source head."""
    drawn = np.full(len(src.x), -1)
    drawn[src.weld] = np.arange(len(src.weld))
    back = []
    for a in "LR":
        t, w, miss = chart(src.uv[drawn[src.curve("goz", "B", a)]])
        back.append((x[tri[t]] * np.c_[1 - w.sum(1), w][..., None]).sum(1))
        print("wet edge: farthest from the layout %.4f" % miss.max())
    return back


def halves(ring, inner, outer):
    """Closed line -> its upper and lower half from the inner to the outer corner."""
    i, o = (int(np.linalg.norm(ring - c, axis=1).argmin()) for c in (inner, outer))
    n = len(ring)
    a = ring[np.arange(i, i + (o - i) % n + 1) % n]
    b = ring[np.arange(i, i - (i - o) % n - 1, -1) % n]
    return (a, b) if a[:, 1].mean() > b[:, 1].mean() else (b, a)


def curves(line, back, centres):
    out = {}
    for k, side in enumerate(("left", "right")):
        up, low, c = line[2 * k], line[2 * k + 1], centres[k]
        first, last = low[0, 0], 0.5 * (up[-1, 0] + low[-1, 0])
        wet_up, wet_low = halves(back[k], first, last)
        front = lambda e: np.concatenate([first[None], e[1:-1, 0], last[None]])  # noqa: E731
        # The shelf ends on the skin: 1 mm out on the upper lid, 4 mm on the lower one, 0 at the corners.
        far = lambda e, mm: np.concatenate([first[None], np.stack([walk(r, mm) for r in e[1:-1]]), last[None]])  # noqa: E731
        out[side] = {n: even(p) - c for n, p in (("ustOn", front(up)), ("ustArka", wet_up), ("altOn", front(low)), ("altArka", wet_low),
                                                 ("ustDis", far(up, 1.0)), ("altDis", far(low, 4.0)))}
    return out


def walk(row, mm):
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(row, axis=0), axis=1))]
    return np.array([np.interp(mm, s, row[:, k]) for k in range(3)])


def build(curve, frames, kapak, folder):
    folder.mkdir(parents=True, exist_ok=True)
    table = {s: {n: v.tolist() for n, v in c.items()} | {"turn": frames[s][0], "wet": frames[s][1]} for s, c in curve.items()}
    (folder / "curves.json").write_text(json.dumps(table), encoding="utf-8")
    subprocess.run(["node", os.path.join(HERE, "eye_parts.mjs"), kapak, str(folder / "curves.json"), str(folder)], check=True, stdin=subprocess.DEVNULL)
    read = lambda s, n, c: np.fromfile(folder / f"{s}_{n}.bin", np.float32).reshape(-1, c)  # noqa: E731
    both = lambda n, c: np.concatenate([read(s, n, c) for s in ("left", "right")])  # noqa: E731
    return both("positions", 3), both("normals", 3), both("params", 4), [read(s, "packed", 4) for s in ("left", "right")]


def looking(axis):
    """Rotation without roll whose third row is the direction of the eye (rows: axes of the eyeball in the head)."""
    x, y, z = axis
    k = 1 / (1 + z)
    return np.array([[1 - k * x * x, -k * x * y, -x], [-k * x * y, 1 - k * y * y, -y], [x, y, z]])


def main(pool, person, source, human_pool, eyes, kapak, folder, out, gaze=None):
    src = Nobody(human_pool, source)
    s = src.person
    balls = s["eye_ball_positions"].astype(float)
    old_c = 1e3 * balls.reshape(2, -1, 3).mean(1)
    frames = {}
    for side in ("left", "right"):
        d = s["eye_" + side].view(np.float32).reshape(-1)
        frames[side] = ([d[52 + 4 * k:55 + 4 * k].tolist() for k in range(3)], float(d[78]))
    # The same way on the source head must give what its file holds.
    x = src.x[src.weld]
    ring = [src.curve("goz", "B", a) for a in "LR"]
    line = nodes(x, src.triangles, s)
    p, n, e, packed = build(curves(line, [src.x[r] for r in ring], old_c), frames, kapak, Path(folder) / "check")
    far = np.linalg.norm(p - s["eye_mesh_positions"], axis=1)
    print("source rebuilt: eye parts off by median %.3f, 95 %% %.3f mm; curves %.3f mm" % (
        np.median(far), np.quantile(far, 0.95), np.abs(packed[0] - s["eye_left"].view(np.float32).reshape(-1)[CURVES:CURVES + 384].reshape(-1, 4))[6:-6].mean()))

    P, H = yrnb.read(pool), yrnb.read(person)
    x, uv, tri = surface(P, H)
    chart = Chart(uv, tri)
    c = json.loads(Path(eyes).read_text(encoding="utf-8"))
    centres = np.array([c.get("left", old_c[0]), c.get("right", old_c[1])], float)
    back = wet_edges(src, chart, x, tri)
    iris = 0.0
    if gaze:
        with np.load(gaze) as g:
            frames = {side: (looking(g["axis_" + side]).tolist(), wet) for side, (_, wet) in frames.items()}
            centres = np.array([g["centre_left"], g["centre_right"]])
            if "iris_left" in g:
                iris = float(np.clip((g["iris_left"] + g["iris_right"]) / 2 / IRIS_MM - 1, 0, IRIS_MORE))
    curve = curves(nodes(x, tri, H), back, centres)
    for side, k in curve.items():
        away = np.linalg.norm(k["ustArka"], axis=1), np.linalg.norm(k["altArka"], axis=1)
        print(side, "wet edges from the centre: upper %.2f..%.2f lower %.2f..%.2f mm, corners x %.1f %.1f, opening %.1f mm" % (
            *np.quantile(away[0][8:-8], [0.05, 0.95]), *np.quantile(away[1][8:-8], [0.05, 0.95]), k["ustOn"][0, 0], k["ustOn"][-1, 0], (k["ustOn"][:, 1] - k["altOn"][:, 1]).max()))
    p, n, e, packed = build(curve, frames, kapak, Path(folder) / "new")
    out_arrays = {"eye_mesh_positions": p, "eye_mesh_normals": n, "eye_mesh_params": e}
    half = len(balls) // 2
    moved = balls.copy()
    for k, side in enumerate(("left", "right")):
        moved[k * half:(k + 1) * half] += 1e-3 * (centres[k] - old_c[k])
        d = s["eye_" + side].copy()
        f = d.view(np.float32).reshape(-1)
        f[CURVES:CURVES + 384] = packed[k].reshape(-1)
        for first in (52, 64):  # now and in the previous frame
            f[first:first + 12].reshape(3, 4)[:, :3] = frames[side][0]
        f[76:78] = PUPIL
        f[944:947] = IRIS_TINT
        f[IRIS_SCALE] = iris
        sign = 1 if k == 0 else -1
        f[CORNERS], f[CORNERS + 1] = curve[side]["ustOn"][0, 0] * sign, curve[side]["ustOn"][-1, 0] * sign
        out_arrays["eye_" + side] = d
        g = s["eye_" + side + "_frame"].copy()
        g.view(np.float32).reshape(-1)[:3] += (1e-3 * (centres[k] - old_c[k])).astype(np.float32)
        out_arrays["eye_" + side + "_frame"] = g
    out_arrays["eye_ball_positions"] = moved.astype(np.float32)
    np.savez(out, **out_arrays)


if __name__ == "__main__":
    main(*sys.argv[1:])
