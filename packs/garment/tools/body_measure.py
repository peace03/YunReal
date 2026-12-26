"""GarmentCode body measurements (cm) from a conditioned YunReal character GLB.

GarmentCode's sample bodies are SMPL-derived / separately attributed and are not used: heights and
lengths, girths, slopes and front / back splits come from the character's own joints and from plane cuts
through its triangles (not vertex bands: a low-poly thigh has too few vertices per band).
"""
from __future__ import annotations

import json
import struct

import numpy as np
from scipy.spatial import ConvexHull

_DTYPE = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
_WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def read_character(path):
    """(vertices, joints per vertex, weights, joint names, joint world positions, parents, triangles)."""
    data = open(path, "rb").read()
    n = struct.unpack_from("<I", data, 12)[0]
    g = json.loads(data[20:20 + n])
    blob = data[20 + n + 8:]

    def acc(i):
        a = g["accessors"][i]
        v = g["bufferViews"][a["bufferView"]]
        dt, w = _DTYPE[a["componentType"]], _WIDTH[a["type"]]
        off = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = v.get("byteStride") or np.dtype(dt).itemsize * w
        raw = np.frombuffer(blob, np.uint8, stride * (a["count"] - 1) + np.dtype(dt).itemsize * w, off)
        idx = np.arange(a["count"])[:, None] * stride + np.arange(np.dtype(dt).itemsize * w)
        return raw[idx].copy().view(dt).reshape(a["count"], w)

    skin = g["skins"][0]
    nodes = g["nodes"]
    parent = {c: i for i, nd in enumerate(nodes) for c in nd.get("children", [])}

    def world(i):
        p = np.array(nodes[i].get("translation", [0, 0, 0]), float)
        return p + world(parent[i]) if i in parent else p  # rest rotations are identity

    names = [nodes[i]["name"] for i in skin["joints"]]
    pos = np.array([world(i) for i in skin["joints"]])
    par = [skin["joints"].index(parent[i]) if parent.get(i) in skin["joints"] else -1 for i in skin["joints"]]
    prim = g["meshes"][0]["primitives"][0]
    at = prim["attributes"]
    tris = acc(prim["indices"]).astype(int).reshape(-1, 3)
    return acc(at["POSITION"]), acc(at["JOINTS_0"]).astype(int), acc(at["WEIGHTS_0"]), names, pos, par, tris


ARM = ("clavicle", "upperarm", "lowerarm", "hand", "thumb", "index", "middle", "ring", "pinky")


def cut(v, tris, point, normal):
    """Points where the triangles' edges cross the plane."""
    d = (v - point) @ normal
    e = np.concatenate([tris[:, [0, 1]], tris[:, [1, 2]], tris[:, [2, 0]]])
    a, b = d[e[:, 0]], d[e[:, 1]]
    e, a, b = e[a * b < 0], a[a * b < 0], b[a * b < 0]
    t = (a / (a - b))[:, None]
    return v[e[:, 0]] * (1 - t) + v[e[:, 1]] * t


def tape(p2):
    """Tape measure around a section: (girth, part of it behind the side points), metres; column 1 = front."""
    h = p2[ConvexHull(p2).vertices]
    left, right = int(h[:, 0].argmin()), int(h[:, 0].argmax())
    arc = lambda a, b: np.linalg.norm(np.diff(h[[k % len(h) for k in range(a, b + 1)]], axis=0), axis=1).sum()
    # The hull is counter-clockwise: left -> right runs along the low-z (back) side.
    back = arc(left, right if right > left else right + len(h))
    return float(arc(0, len(h))), float(back)


def measure(path, clearance_cm=0.5):
    """Body measurements in cm. Girths are taken `clearance_cm` off the skin, where the cloth lies."""
    v, vj, vw, names, jp, _, tris = read_character(path)
    v = v.astype(float)
    j = {n: jp[i] for i, n in enumerate(names)}
    arm = np.array([any(k in n for k in ARM[1:]) for n in names])
    arm_w = (arm[vj] * vw).sum(1)
    torso = tris[(arm_w[tris] < 0.5).all(1)]
    up = np.array([0.0, 1.0, 0.0])
    ease = 2 * np.pi * clearance_cm

    def section(y, side=0):
        p = cut(v, torso, np.array([0, y, 0]), up)[:, [0, 2]]
        p = p[p[:, 0] > 0] if side else p
        if len(p) < 6:
            raise ValueError(f"no body cross-section at y={y:.3f}")
        return p

    def girth(y, side=0):
        return tape(section(y, side))

    def outline(x):
        """Top of the shoulders / neck base at |x| (below the jaw)."""
        p = cut(v, tris, np.array([x, 0, 0]), np.array([1.0, 0, 0]))
        p = p[(np.abs(p[:, 2] - j["upperarm_l"][2]) < 0.05) & (p[:, 1] < neck_y + 0.09)]
        return float(p[:, 1].max()) if len(p) else np.nan

    height = float(v[:, 1].max())
    neck_y, pelvis_y, shoulder_x = j["neck_01"][1], j["pelvis"][1], j["upperarm_l"][0]
    # Neck base: walking in from the shoulder joint, the outline turns steeper than 45 degrees.
    xs = np.arange(shoulder_x, 0.02, -0.0025)
    ys = np.array([outline(x) for x in xs])
    steep = np.nonzero(ys[4:] - ys[:-4] > 0.01)[0]
    k = int(steep[0]) if len(steep) else len(xs) // 2
    neck_x, neck_base_y = float(xs[k]), float(ys[k])
    shoulder_y = float(np.nanmedian(ys[:4]))
    slope = float(np.degrees(np.arctan2(neck_base_y - shoulder_y, shoulder_x - neck_x)))
    # Armpit: lowest height where arm skin still touches the torso side.
    joint = v[(arm_w > 0.35) & (arm_w < 0.65) & (v[:, 0] > 0)]
    armpit_y = float(np.percentile(joint[:, 1], 3))
    # Crotch: lowest point of the centre line above mid thigh.
    centre = v[(np.abs(v[:, 0]) < 0.01) & (v[:, 1] > 0.6 * pelvis_y)]
    crotch_y = float(centre[:, 1].min())
    bust_y = max(np.arange(armpit_y - 0.12, armpit_y - 0.005, 0.005), key=lambda y: girth(y)[0])
    waist_y = min(np.arange(pelvis_y + 0.05, bust_y - 0.08, 0.005), key=lambda y: girth(y)[0])
    # Hip line: the highest level that is nearly as wide as the widest one, so the pattern does not
    # run a straight taper through a full upper hip.
    hip_ys = np.arange(crotch_y + 0.05, waist_y - 0.08, 0.005)
    hip_g = np.array([girth(y)[0] for y in hip_ys])
    hip_y = float(hip_ys[np.nonzero(hip_g >= 0.96 * hip_g.max())[0][-1]])
    (bust, bust_b), (waist, waist_b), (hips, hips_b) = girth(bust_y), girth(waist_y), girth(hip_y)
    hips, hips_b = float(hip_g.max()), hips_b * float(hip_g.max()) / hips
    leg = girth(crotch_y - 0.02, 1)[0]
    knee_y = j["calf_l"][1]
    chest, seat = section(bust_y - 0.02), section(hip_y)
    tip = chest[(chest[:, 0] > 0.02)][:, :]
    bum = seat[(seat[:, 0] > 0.02)][:, :]
    d = j["hand_l"] - j["lowerarm_l"]
    d /= np.linalg.norm(d)
    ring = cut(v, tris, j["hand_l"], d) - j["hand_l"]
    ring = ring[np.linalg.norm(ring, axis=1) < 0.08]
    wrist = float(ConvexHull(ring @ np.linalg.svd(ring)[2][:2].T).area)
    upper = j["upperarm_l"] - j["lowerarm_l"]
    bicep_c = j["upperarm_l"] - upper * 0.45
    ring = cut(v, tris[(arm_w[tris] > 0.5).all(1)], bicep_c, upper / np.linalg.norm(upper)) - bicep_c
    ring = ring[(np.linalg.norm(ring, axis=1) < 0.12)]
    bicep = float(ConvexHull(ring @ np.linalg.svd(ring)[2][:2].T).area)
    side = float(np.degrees(np.arctan2(seat[:, 0].max() - section(waist_y)[:, 0].max(), waist_y - hip_y)))

    def girth_cm(g):
        return g * 100 + ease

    body = {
        "height": height * 100,
        "head_l": (height - neck_base_y) * 100,  # patterns hang from the neck base, not from the neck joint
        "neck_w": 2 * neck_x * 100,
        "shoulder_w": 2 * shoulder_x * 100,
        "shoulder_incl": float(np.clip(slope, 5, 35)),
        "armscye_depth": (shoulder_y - armpit_y) * 100,
        "arm_length": (np.linalg.norm(upper) + np.linalg.norm(j["hand_l"] - j["lowerarm_l"])) * 100,
        "arm_pose_angle": float(np.degrees(np.arcsin(np.clip(upper[1] / np.linalg.norm(upper), -1, 1)))),
        "wrist": girth_cm(wrist),
        "bust": girth_cm(bust),
        "underbust": girth_cm(girth(bust_y - 0.08)[0]),
        "waist": girth_cm(waist),
        "hips": girth_cm(hips),
        "back_width": girth_cm(bust) * bust_b / bust,
        "waist_back_width": girth_cm(waist) * waist_b / waist,
        "hip_back_width": girth_cm(hips) * hips_b / hips,
        "bust_points": 2 * float(tip[tip[:, 1].argmax(), 0]) * 100,
        "bum_points": 2 * float(bum[bum[:, 1].argmin(), 0]) * 100,
        "bust_line": (neck_base_y - bust_y) * 100 + 4,
        "vert_bust_line": (neck_base_y - bust_y) * 100,
        "waist_line": (neck_base_y - waist_y) * 100,
        "waist_over_bust_line": (neck_base_y - waist_y) * 100 + 3.7,
        "hips_line": (waist_y - hip_y) * 100,
        "crotch_hip_diff": (hip_y - crotch_y) * 100,
        "hip_inclination": float(np.clip(side, 3, 25)),
        "leg_circ": girth_cm(leg),
    }
    waist_sec = section(waist_y)
    extra = {  # not GarmentCode parameters: presets and the panel placement use them
        "bicep": girth_cm(bicep),
        "knee_circ": girth_cm(girth(knee_y, 1)[0]),
        "calf_circ": girth_cm(max(girth(y, 1)[0] for y in np.arange(knee_y - 0.2, knee_y - 0.08, 0.02))),
        "crotch_height": crotch_y * 100,
        "waist_height": waist_y * 100,
        "centre_z": float(waist_sec[:, 1].min() + waist_sec[:, 1].max()) * 50,
    }
    return ({k: round(float(x), 4) for k, x in body.items()}, {k: round(float(x), 4) for k, x in extra.items()})


SHARED = ("height", "shoulder_width", "chest", "waist", "hip", "arm_length", "inseam", "neck")


def shared_measurements(path, body=None, extra=None, clearance_cm=0.5):
    """The same body as schemas/yun.body_measurements.schema.json: metres, girths on the skin."""
    if body is None:
        body, extra = measure(path, clearance_cm)
    v, vj, vw, names, jp, _, tris = read_character(path)
    v = v.astype(float)
    j = {n: jp[i] for i, n in enumerate(names)}
    ease = 2 * np.pi * clearance_cm
    # Neck: smallest girth between the neck base and the chin, cut square to the neck.
    axis = j["head"] - j["neck_01"]
    axis /= np.linalg.norm(axis)
    girths = []
    for t in np.arange(0.0, 0.09, 0.005):
        c = j["neck_01"] + axis * t
        p = cut(v, tris, c, axis) - c
        p = p[np.linalg.norm(p, axis=1) < 0.11]
        if len(p) > 6:
            u = np.cross(axis, [1.0, 0, 0])
            u /= np.linalg.norm(u)
            girths.append(float(ConvexHull(np.stack([p @ np.cross(u, axis), p @ u], 1)).area))
    m = {"height": body["height"], "shoulder_width": body["shoulder_w"], "chest": body["bust"] - ease,
         "waist": body["waist"] - ease, "hip": body["hips"] - ease, "arm_length": body["arm_length"],
         "inseam": extra["crotch_height"], "neck": min(girths) * 100}
    return {"version": 1, "units": "m", **{k: round(m[k] / 100, 5) for k in SHARED}}
