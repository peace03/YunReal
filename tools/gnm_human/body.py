"""Meshes a virtual person has besides the head skin: teeth, gums and tongue of GNM Head, and an MHR v1.2.2 body in a plain
long-sleeved outfit welded to the lower rim of the head. All positions in the renderer frame (m)."""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "packs/body/tools"))
import mhr_body  # noqa: E402
from body_measure import Tape  # noqa: E402
from mhr_rig import MhrRig  # noqa: E402

# linear albedo and gloss
TEETH, GUMS, TONGUE = (0.55, 0.50, 0.40, 0.8), (0.22, 0.045, 0.045, 0.55), (0.24, 0.055, 0.055, 0.35)
SKIN, SHOES = np.array((0.42, 0.24, 0.17, 0.25)), (0.02, 0.016, 0.014, 0.4)
EASE = 0.005  # cloth over the body, m


def normals(x, t):
    f = np.cross(x[t[:, 1]] - x[t[:, 0]], x[t[:, 2]] - x[t[:, 0]])
    n = np.stack([np.bincount(t.reshape(-1), np.repeat(f[:, k], 3), minlength=len(x)) for k in range(3)], 1)
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


def part(x, shift, material, t):
    return {"positions": x, "shift": shift, "normals": normals(x, t), "material": material, "indices": t}


def compact(mask, triangles):
    """Vertex ids of `mask` and the triangles among them, renumbered."""
    ids = np.nonzero(mask)[0]
    number = np.full(len(mask), -1)
    number[ids] = np.arange(len(ids))
    return ids, number[triangles[mask[triangles].all(1)]]


def oral(head, shape, opened, place):
    """Teeth, gums and tongue, darker the deeper they sit behind the front teeth."""
    g = head.groups
    q = head.quads
    ids, t = compact(g["teeth"] | g["gums"] | g["tongue"], np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]]))
    x = place(shape[ids])
    shift = place(shape[ids] + opened[ids]) - x
    material = np.where(g["tongue"][ids, None], TONGUE, np.where(g["teeth"][ids, None], TEETH, GUMS)).astype(float)
    front = x[g["teeth"][ids], 2].max()
    material[:, :3] *= np.clip(1 - (front - x[:, 2]) / 0.045, 0.2, 1.0)[:, None]
    return part(x, shift, material, t)


def loops(triangles):
    """Open boundary loops as ordered vertex lists, in the orientation of their triangles."""
    e = triangles[:, [0, 1, 1, 2, 2, 0]].reshape(-1, 2)
    have = set(map(tuple, e.tolist()))
    after = {a: b for a, b in have if (b, a) not in have}
    out = []
    while after:
        start, v = next(iter(after.items()))
        loop = [start]
        del after[start]
        while v in after:
            loop.append(v)
            v = after.pop(v)
        out.append(loop)
    return out


def head_mesh(head, skin):
    """The subdivided head skin as triangles."""
    levels = head.levels(2)
    x = skin
    for level in levels:
        x = level.carry(x)
    q = levels[-1].fine_q
    return x, np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]])


def collar_height(p):
    """Height (m, renderer frame) of the crew neck round the neck axis: lower in front than behind, and rising to the shoulders
    at the sides, where the shoulders of the body reach higher than the neckline."""
    front = np.cos(np.arctan2(p[..., 0], p[..., 2] + 0.01))
    side = np.clip((np.abs(p[..., 0]) - 0.04) / 0.06, 0, 1)
    rise = 0.012 * side * side * (3 - 2 * side)
    return -0.163 - 0.022 * np.clip(front, 0, 1) ** 2 + 0.004 * np.clip(-front, 0, 1) + rise


def shell(x, t, material):
    """Shirt over the head skin below the collar: triangles cut at the collar line, then pushed out by EASE."""
    h = x[:, 1] - collar_height(x)  # negative under cloth
    n = normals(x, t)
    points, shade, cut, out = [], [], {}, []

    def vertex(a, b=None):
        key = a if b is None else (min(a, b), max(a, b))
        if key not in cut:
            w = 0.0 if b is None else h[a] / (h[a] - h[b])
            to = a if b is None else b
            cut[key] = len(points)
            points.append(x[a] + w * (x[to] - x[a]))
            shade.append(n[a] + w * (n[to] - n[a]))
        return cut[key]

    for tri in t[(h[t] < 0).any(1)]:
        poly = []
        for a, b in zip(tri, np.roll(tri, -1)):
            if h[a] < 0:
                poly.append(vertex(int(a)))
            if (h[a] < 0) != (h[b] < 0):
                poly.append(vertex(int(a), int(b)))
        out += [(poly[0], poly[i], poly[i + 1]) for i in range(1, len(poly) - 1)]
    points, shade = np.array(points), np.array(shade)
    points += EASE * shade / np.maximum(np.linalg.norm(shade, axis=1, keepdims=True), 1e-12)
    out = np.array(out)
    return part(points, np.zeros_like(points), np.tile(material, (len(points), 1)), out)


def around(points, centre):
    """Angle round the vertical axis through `centre`."""
    return np.arctan2(points[:, 0] - centre[0], points[:, 2] - centre[2])


def zipper(a, b, angle_a, angle_b):
    """Band of triangles between two closed loops (index lists), both walked by rising angle."""
    a, b = a[np.argsort(angle_a)], b[np.argsort(angle_b)]
    ta, tb = np.sort(angle_a), np.sort(angle_b)
    i = j = 0
    out = []
    while i < len(a) or j < len(b):
        na = ta[(i + 1) % len(a)] + (2 * np.pi if i + 1 >= len(a) else 0)
        nb = tb[(j + 1) % len(b)] + (2 * np.pi if j + 1 >= len(b) else 0)
        if j >= len(b) or (i < len(a) and na <= nb):
            out.append((a[i % len(a)], b[j % len(b)], a[(i + 1) % len(a)]))
            i += 1
        else:
            out.append((a[i % len(a)], b[j % len(b)], b[(j + 1) % len(b)]))
            j += 1
    return np.array(out)


def figure(folder, preset, skin, head, eyes):
    """The MHR body below the head rim, clothed and welded to it. `skin`: GNM control skin, `eyes`: eyeball centres, both placed."""
    rig = MhrRig.load(str(folder), 1)
    tape = Tape(rig)
    options = {"height": preset["height"], "build": preset["build"], **preset.get("body", {})}
    want = mhr_body.targets(tape.measure(*rig.body()), options)
    (identity, scales), _ = mhr_body.solve(rig, tape, want)
    vertices, joints = rig.body(identity, scales)
    bones, influences = mhr_body.convert(rig, vertices, joints)
    names = [b["name"] for b in bones]
    main = np.array([names[v[0][0]] for v in influences])
    eye = np.mean([next(b["head"] for b in bones if b["name"] == n) for n in ("eye_l", "eye_r")], 0)
    x = 0.01 * (vertices - eye) + np.mean(eyes, 0)
    t = rig.faces

    head_x, head_t = head_mesh(head, skin)
    rim_ids = max(loops(head_t), key=len)
    rim = head_x[rim_ids]
    rim_out = normals(head_x, head_t)[rim_ids]
    centre = rim.mean(0)
    angle, reach = around(rim, centre), np.hypot(rim[:, 0] - centre[0], rim[:, 2] - centre[2])
    order = np.argsort(angle)
    at = around(x, centre)
    rim_y = np.interp(at, angle[order], rim[order, 1], period=2 * np.pi)
    rim_r = np.interp(at, angle[order], reach[order], period=2 * np.pi)
    above = (x[:, 1] > rim_y) & (np.hypot(x[:, 0] - centre[0], x[:, 2] - centre[2]) < rim_r + 0.04)
    above |= np.isin(main, ["head", "jaw", "eye_l", "eye_r"])
    ids, t = compact(~above, t)
    x, main = x[ids], main[ids]

    # The cut loop nearest the rim moves onto it; vertices near it follow, fading out over 14 cm.
    cut = min(loops(t), key=lambda l: np.linalg.norm(x[l].mean(0) - centre))
    cut = np.array(cut)
    near = cKDTree(rim).query(x[cut])[1]
    delta = rim[near] - x[cut]
    distance, which = cKDTree(x[cut]).query(x)
    follow = np.clip(1 - distance / 0.14, 0, 1)
    follow = follow * follow * (3 - 2 * follow)  # the shoulders come down with the neckline instead of standing as two humps
    moved = x + delta[which] * follow[:, None]
    moved[cut] = rim[near]
    n = normals(moved, t)
    hands = np.array([m.startswith(("hand", "thumb", "index", "middle", "ring", "pinky")) for m in main])
    feet = np.array([m.startswith(("foot", "ball")) for m in main])
    legs = np.array([m.startswith(("thigh", "calf", "pelvis")) for m in main])
    material = np.tile([*preset["shirt"], 0.06], (len(moved), 1))
    material[legs] = [*preset["pants"], 0.08]
    material[feet] = SHOES
    skin_tone = SKIN.copy()
    skin_tone[:3] *= np.array([1.0, 1.06, 1.1]) ** (2 * (1 - preset["melanin"]))
    material[hands] = skin_tone
    moved += n * (EASE * ~hands)[:, None]

    # Band from the rim of the head to the cut, so that no gap stays between the samples of the two loops.
    base = len(moved)
    band = zipper(np.arange(base, base + len(rim)), cut, angle, around(moved[cut], centre))
    flip = np.cross(*(np.concatenate([moved, rim])[band[:, k]] - np.concatenate([moved, rim])[band[:, 0]] for k in (1, 2)))
    outward = np.concatenate([moved, rim])[band].mean(1) - centre
    band[(flip * outward).sum(1) < 0] = band[(flip * outward).sum(1) < 0][:, ::-1]
    x = np.concatenate([moved, rim + EASE * rim_out])
    t = np.concatenate([t, band])
    material = np.concatenate([material, np.tile([*preset["shirt"], 0.06], (len(rim), 1))])
    print("body: %d vertices, %d triangles; cut loop %d points on a rim of %d, largest move %.1f mm" % (
        len(x), len(t), len(cut), len(rim), 1e3 * np.linalg.norm(delta, axis=1).max()))
    body = part(x, np.zeros_like(x), material, t)
    return [body, shell(head_x, head_t, [*preset["shirt"], 0.06])]


def joined(*parts):
    """Entries of the .yhuman file for one combined extra mesh."""
    offsets = np.cumsum([0, *(len(p["positions"]) for p in parts[:-1])])
    out = {"extra_" + name: np.concatenate([p[name] for p in parts]).astype(np.float32) for name in ("positions", "shift", "normals", "material")}
    out["extra_indices"] = np.concatenate([p["indices"] + o for p, o in zip(parts, offsets)]).astype(np.uint32)
    return out
