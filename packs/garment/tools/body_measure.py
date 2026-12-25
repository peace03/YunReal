"""GarmentCode body measurements (cm) from a conditioned YunReal character GLB.

GarmentCode's sample bodies are SMPL-derived / separately attributed and are not used: heights and
girths come from the character's own joints and mesh cross-sections. Measurements a static mesh does
not give (slope angles, dart points, ...) are fixed typical values or scaled from the girths.
"""
from __future__ import annotations

import json
import struct

import numpy as np
from scipy.spatial import ConvexHull

_DTYPE = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
_WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def read_character(path):
    """(vertices, joints per vertex, weights, joint names, joint world positions, parents)."""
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
    prim = g["meshes"][0]["primitives"][0]["attributes"]
    return acc(prim["POSITION"]), acc(prim["JOINTS_0"]).astype(int), acc(prim["WEIGHTS_0"]), names, pos, par


def measure(path):
    v, vj, vw, names, jp, _ = read_character(path)
    j = {n: jp[i] for i, n in enumerate(names)}
    arm = np.array([any(k in n for k in ("upperarm", "lowerarm", "hand", "thumb", "index", "middle", "ring", "pinky"))
                    for n in names])
    torso = (arm[vj] * vw).sum(1) < 0.4

    def girth(y, mask, band=0.015):
        p = v[mask & (np.abs(v[:, 1] - y) < band)][:, [0, 2]]
        if len(p) < 3:
            raise ValueError(f"no body cross-section at y={y:.3f}")
        return float(ConvexHull(p).area) * 100  # 2D hull "area" is its perimeter

    height = float(v[:, 1].max()) * 100
    neck_y, pelvis_y = j["neck_01"][1], j["pelvis"][1]
    hip_y = pelvis_y - 0.03
    shoulder_y = j["upperarm_l"][1]
    # Bust = widest girth below the shoulders, waist = narrowest girth below the bust.
    bust_y = max(np.arange(shoulder_y - 0.2, shoulder_y - 0.05, 0.01), key=lambda y: girth(y, torso))
    waist_y = min(np.arange(pelvis_y + 0.05, bust_y - 0.08, 0.01), key=lambda y: girth(y, torso))
    # Crotch: highest height where the legs still separate on the centre line.
    centre = v[np.abs(v[:, 0]) < 0.01]
    crotch_y = float(centre[centre[:, 1] > 0.5 * pelvis_y, 1].min())
    bust, waist, hips = girth(bust_y, torso), girth(waist_y, torso), girth(hip_y, torso)
    thigh_y = crotch_y - 0.05
    leg = girth(thigh_y, (v[:, 0] > 0.0) & torso)
    wrist = j["hand_l"]
    d = j["hand_l"] - j["lowerarm_l"]
    d /= np.linalg.norm(d)
    around = v - wrist
    along = around @ d
    ring = around - along[:, None] * d
    near = (np.abs(along) < 0.015) & (np.linalg.norm(ring, axis=1) < 0.08)
    a = np.linalg.svd(ring[near])[2][:2]
    wrist_girth = float(ConvexHull(ring[near] @ a.T).area) * 100
    neck_band = v[torso & (np.abs(v[:, 1] - (neck_y + 0.02)) < 0.015)]
    upper = j["upperarm_l"] - j["lowerarm_l"]
    body = {
        "height": height,
        "head_l": height - neck_y * 100,
        "neck_w": float(np.ptp(neck_band[:, 0])) * 100,
        "shoulder_w": abs(j["upperarm_l"][0] - j["upperarm_r"][0]) * 100,
        "shoulder_incl": 21.7,
        "armscye_depth": 12.9 * height / 172,
        "arm_length": (np.linalg.norm(upper) + np.linalg.norm(j["hand_l"] - j["lowerarm_l"])) * 100,
        "arm_pose_angle": float(np.degrees(np.arcsin(np.clip(upper[1] / np.linalg.norm(upper), -1, 1)))),
        "wrist": wrist_girth,
        "bust": bust,
        "underbust": bust * 0.87,
        "waist": waist,
        "hips": hips,
        "back_width": bust * 0.477,
        "waist_back_width": waist * 0.464,
        "hip_back_width": hips * 0.53,
        "bust_points": 16.9 * bust / 99.8,
        "bum_points": 18.2 * hips / 103.5,
        "bust_line": (neck_y - bust_y) * 100 + 4,
        "vert_bust_line": (neck_y - bust_y) * 100,
        "waist_line": (neck_y - waist_y) * 100,
        "waist_over_bust_line": (neck_y - waist_y) * 100 + 3.7,
        "hips_line": (waist_y - hip_y) * 100,
        "crotch_hip_diff": (hip_y - crotch_y) * 100,
        "hip_inclination": 9.9,
        "leg_circ": leg,
    }
    return {k: round(float(x), 4) for k, x in body.items()}
