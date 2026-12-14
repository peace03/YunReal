# Path C cabin: box/prism geometry with real-world-scaled planar UVs, textured with CC0 Poly Haven
# scans (weathered_plank_siding, corrugated_iron_02, mossy_rock). Cabin local frame: floor centre at
# origin, front (door) faces +Z, ridge along X. Same footprint as path A (7.2 x 4.8 m).
import math
import os

import numpy as np

from gltf_io import compute_tangents, write_glb

W, D, H, FL = 7.2, 4.8, 2.6, 0.45  # footprint x, z, wall height, floor height
PITCH = 22.0
T = 0.14  # wall thickness
SIDING_TILE = 1.57  # m (Poly Haven dimensions)
ROOF_TILE = 2.7


class Builder:
    def __init__(self):
        self.parts = {}

    def _face(self, mat, pts, nrm, uv):
        p = self.parts.setdefault(mat, {"pos": [], "nrm": [], "uv": [], "idx": []})
        base = len(p["pos"])
        p["pos"].extend(pts)
        p["nrm"].extend([nrm] * len(pts))
        p["uv"].extend(uv)
        for k in range(1, len(pts) - 1):
            p["idx"].extend([base, base + k, base + k + 1])

    def box(self, mat, size, M=None, tile=1.0, uv_off=(0.0, 0.0)):
        """Axis box of `size` centred at origin, transformed by 4x4 M; planar UV in metres / tile."""
        M = np.eye(4) if M is None else M
        hx, hy, hz = (s / 2 for s in size)
        R = M[:3, :3]
        for axis in range(3):
            for sgn in (-1, 1):
                n = np.zeros(3)
                n[axis] = sgn
                u_ax, v_ax = {0: (2, 1), 1: (0, 2), 2: (0, 1)}[axis]
                h = (hx, hy, hz)
                corners = []
                for cu, cv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    c = np.zeros(3)
                    c[axis] = sgn * h[axis]
                    c[u_ax] = cu * h[u_ax]
                    c[v_ax] = cv * h[v_ax]
                    corners.append(c)
                # winding: counter-clockwise seen from outside
                if np.dot(np.cross(corners[1] - corners[0], corners[2] - corners[0]), n) < 0:
                    corners = corners[::-1]
                wp = [(M @ np.append(c, 1.0))[:3] for c in corners]
                # planar UV from world-scaled local coords (u horizontal, v vertical/along slope)
                uv = [((c[u_ax] + uv_off[0]) / tile, -(c[v_ax] + uv_off[1]) / tile) for c in corners]
                wn = R @ n
                self._face(mat, wp, wn / np.linalg.norm(wn), uv)

    def tri_prism(self, mat, half_w, rise, thick, M, tile):
        """Gable triangle (base 2*half_w along local X at y=0, apex at y=rise), extruded in Z."""
        a, b, c = np.array([-half_w, 0, 0]), np.array([half_w, 0, 0]), np.array([0, rise, 0])
        R = M[:3, :3]
        for sgn in (-1, 1):
            off = np.array([0, 0, sgn * thick / 2])
            pts = [a + off, b + off, c + off] if sgn > 0 else [b + off, a + off, c + off]
            wp = [(M @ np.append(q, 1.0))[:3] for q in pts]
            uv = [(q[0] / tile, -q[1] / tile) for q in pts]
            n = R @ np.array([0, 0, sgn], float)
            self._face(mat, wp, n, uv)

    def cylinder(self, mat, r, h, at, seg=16):
        for i in range(seg):
            a0, a1 = 2 * math.pi * i / seg, 2 * math.pi * (i + 1) / seg
            pts = [np.array(at) + [r * math.cos(a), y, r * math.sin(a)] for a, y in ((a0, 0), (a1, 0), (a1, h), (a0, h))]
            pts = pts[::-1]
            n = np.array([math.cos((a0 + a1) / 2), 0, math.sin((a0 + a1) / 2)])
            self._face(mat, pts, n, [(i / seg, 0), ((i + 1) / seg, 0), ((i + 1) / seg, h), (i / seg, h)][::-1])
        top = [np.array(at) + [r * math.cos(2 * math.pi * i / seg), h, r * math.sin(2 * math.pi * i / seg)] for i in range(seg)]
        self._face(mat, top[::-1], np.array([0, 1.0, 0]), [(0.5, 0.5)] * seg)


def tr(x, y, z):
    M = np.eye(4)
    M[:3, 3] = (x, y, z)
    return M


def rot_x(deg):
    a = math.radians(deg)
    M = np.eye(4)
    M[1, 1], M[1, 2], M[2, 1], M[2, 2] = math.cos(a), -math.sin(a), math.sin(a), math.cos(a)
    return M


def rot_y(deg):
    a = math.radians(deg)
    M = np.eye(4)
    M[0, 0], M[0, 2], M[2, 0], M[2, 2] = math.cos(a), math.sin(a), -math.sin(a), math.cos(a)
    return M


def wall(b, length, holes, M):
    """Wall along local X (centred), height H from y=FL; holes = [(x centre, width, y0, y1)]."""
    xs = [-length / 2]
    for cx, w, _, _ in sorted(holes):
        xs += [cx - w / 2, cx + w / 2]
    xs.append(length / 2)
    hole_at = {round(cx - w / 2, 4): (y0, y1) for cx, w, y0, y1 in holes}
    for i in range(len(xs) - 1):
        x0, x1 = xs[i], xs[i + 1]
        if x1 - x0 < 1e-4:
            continue
        cx = (x0 + x1) / 2
        spans = [(0.0, H)]
        if round(x0, 4) in hole_at:
            y0, y1 = hole_at[round(x0, 4)]
            spans = [(0.0, y0), (y1, H)]
        for s0, s1 in spans:
            if s1 - s0 < 1e-4:
                continue
            b.box("siding", (x1 - x0, s1 - s0, T), M @ tr(cx, FL + (s0 + s1) / 2, 0), SIDING_TILE,
                  uv_off=(cx, FL + (s0 + s1) / 2))


def build_cabin(mesh_dir, dl_dir):
    b = Builder()
    door = (-2.2, 0.9, 0.0, 2.0)
    win_front = (0.8, 1.1, 1.05, 1.95)
    win_side = (0.4, 0.9, 1.05, 1.95)
    wall(b, W, [door, win_front], tr(0, 0, D / 2 - T / 2))
    wall(b, W, [], tr(0, 0, -D / 2 + T / 2) @ rot_y(180))
    wall(b, D - 2 * T, [win_side], tr(W / 2 - T / 2, 0, 0) @ rot_y(90))
    wall(b, D - 2 * T, [], tr(-W / 2 + T / 2, 0, 0) @ rot_y(-90))
    rise = math.tan(math.radians(PITCH)) * (D / 2)
    for sx in (-1, 1):
        b.tri_prism("siding", D / 2, rise, T, tr(sx * (W / 2 - T / 2), FL + H, 0) @ rot_y(90), SIDING_TILE)
    # roof: two corrugated slabs, ribs run down the slope (texture V), 0.45 m eave / 0.35 m gable overhang
    half = D / 2 + 0.45
    slab = half / math.cos(math.radians(PITCH))
    for s in (-1, 1):
        M = tr(0, FL + H + rise - math.tan(math.radians(PITCH)) * half / 2 + 0.06, s * half / 2) @ rot_x(s * PITCH)
        b.box("roof", (W + 0.7, 0.04, slab), M, ROOF_TILE)
        # fascia board under the eave edge
        b.box("trim", (W + 0.7, 0.16, 0.04), M @ tr(0, -0.08, s * slab / 2), SIDING_TILE)
    b.box("roof", (W + 0.72, 0.06, 0.22), tr(0, FL + H + rise + 0.07, 0), ROOF_TILE)  # ridge cap
    # corner boards, door, window frames and glass
    for sx in (-1, 1):
        for sz in (-1, 1):
            b.box("trim", (0.12, H, 0.12), tr(sx * (W / 2 - 0.02), FL + H / 2, sz * (D / 2 - 0.02)), SIDING_TILE)
    b.box("door", (0.88, 1.98, 0.05), tr(door[0], FL + 0.99, D / 2 - 0.09), SIDING_TILE)
    b.box("glass", (win_front[1], win_front[3] - win_front[2], 0.03), tr(win_front[0], FL + 1.5, D / 2 - 0.08))
    b.box("glass", (0.03, win_side[3] - win_side[2], win_side[1]), tr(W / 2 - 0.08, FL + 1.5, win_side[0]))
    for cx, w in ((win_front[0], win_front[1]), (door[0], door[1])):
        top = FL + (win_front[3] if w == win_front[1] else door[3])
        b.box("trim", (w + 0.2, 0.1, 0.06), tr(cx, top + 0.05, D / 2 + 0.02), SIDING_TILE)
    b.box("trim", (win_front[1] + 0.2, 0.06, 0.12), tr(win_front[0], FL + win_front[2] - 0.03, D / 2 + 0.04), SIDING_TILE)
    # floor deck, porch, steps, piers
    b.box("trim", (W, 0.2, D), tr(0, FL - 0.1, 0), SIDING_TILE)
    b.box("deck", (2.3, 0.08, 1.3), tr(door[0], FL - 0.04, D / 2 + 0.65), SIDING_TILE)
    b.box("deck", (1.2, 0.08, 0.35), tr(door[0], FL * 0.5 - 0.04, D / 2 + 1.45), SIDING_TILE)
    b.box("trim", (1.2, FL * 0.5, 0.06), tr(door[0], FL * 0.25, D / 2 + 1.6), SIDING_TILE)
    for sx in (-1, 0, 1):
        for sz in (-1, 1):
            b.box("stone", (0.4, FL + 0.6, 0.4), tr(sx * (W / 2 - 0.35), (FL - 0.6) / 2 - 0.02, sz * (D / 2 - 0.35)), 1.0)
    b.box("stone", (0.4, FL + 0.6, 0.4), tr(door[0], (FL - 0.6) / 2 - 0.02, D / 2 + 1.15), 1.0)
    # stove pipe through the roof (rear slope), with rain cap
    cx, cz = 1.8, -0.9
    ytop = FL + H + rise - math.tan(math.radians(PITCH)) * abs(cz)
    b.cylinder("pipe", 0.1, 1.5, (cx, ytop - 0.2, cz))
    b.cylinder("pipe", 0.2, 0.05, (cx, ytop + 1.3, cz))
    b.box("pipe", (0.34, 0.03, 0.34), tr(cx, ytop + 0.02, cz))

    siding = os.path.join(dl_dir, "weathered_plank_siding", "weathered_plank_siding_{}_2k.{}")
    roof = os.path.join(dl_dir, "corrugated_iron_02", "corrugated_iron_02_{}_2k.{}")
    stone = os.path.join(dl_dir, "mossy_rock", "mossy_rock_{}_2k.{}")
    images = []

    def img(path):
        r = os.path.relpath(path, mesh_dir).replace("\\", "/")
        if r not in images:
            images.append(r)
        return images.index(r)

    def textured(name, fmt, factor=(1, 1, 1, 1), metal=0.0):
        return {"name": name, "doubleSided": False,
                "pbrMetallicRoughness": {"baseColorTexture": {"index": img(fmt.format("diff", "jpg"))},
                                         "metallicRoughnessTexture": {"index": img(fmt.format("arm", "jpg"))},
                                         "baseColorFactor": list(factor), "metallicFactor": metal},
                "normalTexture": {"index": img(fmt.format("nor_gl", "jpg"))}}

    mats = {
        "siding": textured("siding", siding, (0.55, 0.45, 0.38, 1)),
        "trim": textured("trim", siding, (0.32, 0.27, 0.23, 1)),
        "door": textured("door", siding, (0.4, 0.33, 0.28, 1)),
        "deck": textured("deck", siding, (0.5, 0.45, 0.4, 1)),
        "roof": textured("roof", roof, (0.22, 0.18, 0.16, 1), metal=0.5),
        "stone": textured("stone", stone, (0.8, 0.8, 0.8, 1)),
        "glass": {"name": "glass", "pbrMetallicRoughness": {"baseColorFactor": [0.03, 0.035, 0.04, 1],
                                                            "metallicFactor": 0.0, "roughnessFactor": 0.06}},
        "pipe": {"name": "pipe", "pbrMetallicRoughness": {"baseColorFactor": [0.04, 0.04, 0.04, 1],
                                                           "metallicFactor": 0.85, "roughnessFactor": 0.45}},
    }
    prims, out_mats = [], []
    for name, p in b.parts.items():
        pos = np.array(p["pos"], np.float32)
        nrm = np.array(p["nrm"], np.float32)
        uv = np.array(p["uv"], np.float32)
        idx = np.array(p["idx"], np.uint32)
        out_mats.append(mats[name])
        prims.append({"pos": pos, "nrm": nrm, "uv": uv, "idx": idx, "tan": compute_tangents(pos, nrm, uv, idx),
                      "material": len(out_mats) - 1})
    out = os.path.join(mesh_dir, "cabin.glb")
    write_glb(out, prims, out_mats, images)
    return {"out": "cabin.glb", "tris": int(sum(len(p["idx"]) // 3 for p in prims)),
            "chimney_top": [cx, ytop + 1.35, cz]}
