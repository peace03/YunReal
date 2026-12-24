#!/usr/bin/env python3
"""SOMA 77-joint (somaskel77) -> YunReal Character Conditioner / ozz-animation retargeter.

Converts Kimodo v1.2 `somaskel77` motion .npz files into glTF 2.0 / GLB animations appended to a
YunReal Character Conditioner rig (e.g. samples/skyline42/characters/skyline_android.glb +
.character.json), ready for native ozz-animation SoA playback (`YR_ANIM_OZZ=1` / `compress`).

Pure Python + NumPy (no PyTorch or Kimodo runtime required to retarget saved .npz motions).
"""
from __future__ import annotations

import argparse
import copy
import json
import math
import struct
import sys
from pathlib import Path
from typing import Any

import numpy as np

# Exact SOMA 77-joint ordering from nv-tlabs/kimodo v1.2 (kimodo/skeleton/definitions.py).
SOMA77_PARENTS: list[tuple[str, str | None]] = [
    ("Hips", None),
    ("Spine1", "Hips"),
    ("Spine2", "Spine1"),
    ("Chest", "Spine2"),
    ("Neck1", "Chest"),
    ("Neck2", "Neck1"),
    ("Head", "Neck2"),
    ("HeadEnd", "Head"),
    ("Jaw", "Head"),
    ("LeftEye", "Head"),
    ("RightEye", "Head"),
    ("LeftShoulder", "Chest"),
    ("LeftArm", "LeftShoulder"),
    ("LeftForeArm", "LeftArm"),
    ("LeftHand", "LeftForeArm"),
    ("LeftHandThumb1", "LeftHand"),
    ("LeftHandThumb2", "LeftHandThumb1"),
    ("LeftHandThumb3", "LeftHandThumb2"),
    ("LeftHandThumbEnd", "LeftHandThumb3"),
    ("LeftHandIndex1", "LeftHand"),
    ("LeftHandIndex2", "LeftHandIndex1"),
    ("LeftHandIndex3", "LeftHandIndex2"),
    ("LeftHandIndex4", "LeftHandIndex3"),
    ("LeftHandIndexEnd", "LeftHandIndex4"),
    ("LeftHandMiddle1", "LeftHand"),
    ("LeftHandMiddle2", "LeftHandMiddle1"),
    ("LeftHandMiddle3", "LeftHandMiddle2"),
    ("LeftHandMiddle4", "LeftHandMiddle3"),
    ("LeftHandMiddleEnd", "LeftHandMiddle4"),
    ("LeftHandRing1", "LeftHand"),
    ("LeftHandRing2", "LeftHandRing1"),
    ("LeftHandRing3", "LeftHandRing2"),
    ("LeftHandRing4", "LeftHandRing3"),
    ("LeftHandRingEnd", "LeftHandRing4"),
    ("LeftHandPinky1", "LeftHand"),
    ("LeftHandPinky2", "LeftHandPinky1"),
    ("LeftHandPinky3", "LeftHandPinky2"),
    ("LeftHandPinky4", "LeftHandPinky3"),
    ("LeftHandPinkyEnd", "LeftHandPinky4"),
    ("RightShoulder", "Chest"),
    ("RightArm", "RightShoulder"),
    ("RightForeArm", "RightArm"),
    ("RightHand", "RightForeArm"),
    ("RightHandThumb1", "RightHand"),
    ("RightHandThumb2", "RightHandThumb1"),
    ("RightHandThumb3", "RightHandThumb2"),
    ("RightHandThumbEnd", "RightHandThumb3"),
    ("RightHandIndex1", "RightHand"),
    ("RightHandIndex2", "RightHandIndex1"),
    ("RightHandIndex3", "RightHandIndex2"),
    ("RightHandIndex4", "RightHandIndex3"),
    ("RightHandIndexEnd", "RightHandIndex4"),
    ("RightHandMiddle1", "RightHand"),
    ("RightHandMiddle2", "RightHandMiddle1"),
    ("RightHandMiddle3", "RightHandMiddle2"),
    ("RightHandMiddle4", "RightHandMiddle3"),
    ("RightHandMiddleEnd", "RightHandMiddle4"),
    ("RightHandRing1", "RightHand"),
    ("RightHandRing2", "RightHandRing1"),
    ("RightHandRing3", "RightHandRing2"),
    ("RightHandRing4", "RightHandRing3"),
    ("RightHandRingEnd", "RightHandRing4"),
    ("RightHandPinky1", "RightHand"),
    ("RightHandPinky2", "RightHandPinky1"),
    ("RightHandPinky3", "RightHandPinky2"),
    ("RightHandPinky4", "RightHandPinky3"),
    ("RightHandPinkyEnd", "RightHandPinky4"),
    ("LeftLeg", "Hips"),
    ("LeftShin", "LeftLeg"),
    ("LeftFoot", "LeftShin"),
    ("LeftToeBase", "LeftFoot"),
    ("LeftToeEnd", "LeftToeBase"),
    ("RightLeg", "Hips"),
    ("RightShin", "RightLeg"),
    ("RightFoot", "RightShin"),
    ("RightToeBase", "RightFoot"),
    ("RightToeEnd", "RightToeBase"),
]

# Target Character Conditioner joint -> (SOMA77 source joint, SOMA77 child for rest direction, target child for rest direction).
TARGET_TO_SOMA: dict[str, tuple[str, str | None, str | None]] = {
    "pelvis": ("Hips", None, None),
    "spine_01": ("Spine1", "Spine2", "spine_02"),
    "spine_02": ("Spine2", "Chest", "spine_03"),
    "spine_03": ("Chest", "Neck1", "neck_01"),
    "neck_01": ("Neck2", "Head", "head"),
    "head": ("Head", "HeadEnd", None),
    "clavicle_l": ("LeftShoulder", "LeftArm", "upperarm_l"),
    "clavicle_r": ("RightShoulder", "RightArm", "upperarm_r"),
    "upperarm_l": ("LeftArm", "LeftForeArm", "lowerarm_l"),
    "upperarm_r": ("RightArm", "RightForeArm", "lowerarm_r"),
    "lowerarm_l": ("LeftForeArm", "LeftHand", "hand_l"),
    "lowerarm_r": ("RightForeArm", "RightHand", "hand_r"),
    "hand_l": ("LeftHand", "LeftHandMiddle2", "middle_01_l"),
    "hand_r": ("RightHand", "RightHandMiddle2", "middle_01_r"),
    "thigh_l": ("LeftLeg", "LeftShin", "calf_l"),
    "thigh_r": ("RightLeg", "RightShin", "calf_r"),
    "calf_l": ("LeftShin", "LeftFoot", "foot_l"),
    "calf_r": ("RightShin", "RightFoot", "foot_r"),
    "foot_l": ("LeftFoot", "LeftToeBase", "ball_l"),
    "foot_r": ("RightFoot", "RightToeBase", "ball_r"),
    "ball_l": ("LeftToeBase", "LeftToeEnd", None),
    "ball_r": ("RightToeBase", "RightToeEnd", None),
}

for _side, _s_pre, _t_suf in (("l", "Left", "_l"), ("r", "Right", "_r")):
    TARGET_TO_SOMA[f"thumb_01{_t_suf}"] = (f"{_s_pre}HandThumb1", f"{_s_pre}HandThumb2", f"thumb_02{_t_suf}")
    TARGET_TO_SOMA[f"thumb_02{_t_suf}"] = (f"{_s_pre}HandThumb2", f"{_s_pre}HandThumb3", f"thumb_03{_t_suf}")
    TARGET_TO_SOMA[f"thumb_03{_t_suf}"] = (f"{_s_pre}HandThumb3", f"{_s_pre}HandThumbEnd", None)
    for _f_soma, _f_tgt in (("Index", "index"), ("Middle", "middle"), ("Ring", "ring"), ("Pinky", "pinky")):
        TARGET_TO_SOMA[f"{_f_tgt}_01{_t_suf}"] = (f"{_s_pre}Hand{_f_soma}2", f"{_s_pre}Hand{_f_soma}3", f"{_f_tgt}_02{_t_suf}")
        TARGET_TO_SOMA[f"{_f_tgt}_02{_t_suf}"] = (f"{_s_pre}Hand{_f_soma}3", f"{_s_pre}Hand{_f_soma}4", f"{_f_tgt}_03{_t_suf}")
        TARGET_TO_SOMA[f"{_f_tgt}_03{_t_suf}"] = (f"{_s_pre}Hand{_f_soma}4", f"{_s_pre}Hand{_f_soma}End", None)


def _norm(v: np.ndarray) -> np.ndarray:
    n = float(np.linalg.norm(v))
    return v / n if n > 1e-8 else np.zeros_like(v)


def _from_to_rot(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """Minimal-angle 3x3 rotation matrix mapping unit vector a -> unit vector b."""
    ua, ub = _norm(a), _norm(b)
    if np.linalg.norm(ua) < 0.5 or np.linalg.norm(ub) < 0.5:
        return np.eye(3, dtype=np.float64)
    c = float(np.clip(np.dot(ua, ub), -1.0, 1.0))
    if c > 1.0 - 1e-7:
        return np.eye(3, dtype=np.float64)
    if c < -1.0 + 1e-7:
        orth = np.array([0.0, 0.0, 1.0]) if abs(ua[2]) < 0.9 else np.array([1.0, 0.0, 0.0])
        axis = _norm(np.cross(ua, orth))
        # 180 deg rotation about axis: 2*a*a^T - I
        return 2.0 * np.outer(axis, axis) - np.eye(3, dtype=np.float64)
    v = np.cross(ua, ub)
    s2 = float(np.dot(v, v))
    K = np.array([[0.0, -v[2], v[1]], [v[2], 0.0, -v[0]], [-v[1], v[0], 0.0]], dtype=np.float64)
    return np.eye(3, dtype=np.float64) + K + (K @ K) * ((1.0 - c) / max(s2, 1e-12))


def mat3_to_quat_xyzw(R: np.ndarray) -> np.ndarray:
    """Convert 3x3 rotation matrix to glTF quaternion [x, y, z, w]."""
    tr = float(R[0, 0] + R[1, 1] + R[2, 2])
    if tr > 0.0:
        s = math.sqrt(tr + 1.0) * 2.0
        w = 0.25 * s
        x = (R[2, 1] - R[1, 2]) / s
        y = (R[0, 2] - R[2, 0]) / s
        z = (R[1, 0] - R[0, 1]) / s
    elif R[0, 0] > R[1, 1] and R[0, 0] > R[2, 2]:
        s = math.sqrt(1.0 + R[0, 0] - R[1, 1] - R[2, 2]) * 2.0
        w = (R[2, 1] - R[1, 2]) / s
        x = 0.25 * s
        y = (R[0, 1] + R[1, 0]) / s
        z = (R[0, 2] + R[2, 0]) / s
    elif R[1, 1] > R[2, 2]:
        s = math.sqrt(1.0 + R[1, 1] - R[0, 0] - R[2, 2]) * 2.0
        w = (R[0, 2] - R[2, 0]) / s
        x = (R[0, 1] + R[1, 0]) / s
        y = 0.25 * s
        z = (R[1, 2] + R[2, 1]) / s
    else:
        s = math.sqrt(1.0 + R[2, 2] - R[0, 0] - R[1, 1]) * 2.0
        w = (R[1, 0] - R[0, 1]) / s
        x = (R[0, 2] + R[2, 0]) / s
        y = (R[1, 2] + R[2, 1]) / s
        z = 0.25 * s
    q = np.array([x, y, z, w], dtype=np.float64)
    n = float(np.linalg.norm(q))
    return (q / n) if n > 1e-12 else np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float64)


def quat_xyzw_to_mat3(q: np.ndarray) -> np.ndarray:
    x, y, z, w = [float(v) for v in q]
    return np.array(
        [
            [1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - z * w), 2.0 * (x * z + y * w)],
            [2.0 * (x * y + z * w), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - x * w)],
            [2.0 * (x * z - y * w), 2.0 * (y * z + x * w), 1.0 - 2.0 * (x * x + y * y)],
        ],
        dtype=np.float64,
    )


def read_glb(path: Path) -> tuple[dict[str, Any], bytearray]:
    raw = path.read_bytes()
    magic, ver, _length = struct.unpack_from("<III", raw, 0)
    if magic != 0x46546C67 or ver != 2:
        raise ValueError(f"Not a glTF 2.0 GLB: {path}")
    off = 12
    gltf: dict[str, Any] | None = None
    bin_buf = bytearray()
    while off + 8 <= len(raw):
        clen, ctype = struct.unpack_from("<II", raw, off)
        off += 8
        chunk = raw[off : off + clen]
        off += clen
        if ctype == 0x4E4F534A:
            gltf = json.loads(chunk.decode("utf-8"))
        elif ctype == 0x004E4942:
            bin_buf = bytearray(chunk)
    if gltf is None:
        raise ValueError(f"GLB missing JSON chunk: {path}")
    return gltf, bin_buf


def write_glb(path: Path, gltf: dict[str, Any], bin_buf: bytes | bytearray) -> None:
    buf = bytes(bin_buf)
    pad_bin = (-len(buf)) % 4
    if pad_bin:
        buf += b"\x00" * pad_bin
    gltf = copy.deepcopy(gltf)
    if gltf.get("buffers"):
        gltf["buffers"][0]["byteLength"] = len(buf)
    js = json.dumps(gltf, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    pad_js = (-len(js)) % 4
    if pad_js:
        js += b" " * pad_js
    total = 12 + 8 + len(js) + (8 + len(buf) if buf else 0)
    header = struct.pack("<III", 0x46546C67, 2, total)
    chunks = struct.pack("<II", len(js), 0x4E4F534A) + js
    if buf:
        chunks += struct.pack("<II", len(buf), 0x004E4942) + buf
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + chunks)


def extract_target_skeleton(gltf: dict[str, Any]) -> dict[str, Any]:
    skin = gltf["skins"][0]
    nodes = gltf["nodes"]
    joint_nodes = list(skin["joints"])
    node_to_joint = {ni: ji for ji, ni in enumerate(joint_nodes)}
    parent_node: dict[int, int] = {}
    for i, n in enumerate(nodes):
        for c in n.get("children", []):
            parent_node[c] = i

    n_joints = len(joint_nodes)
    names: list[str] = []
    parents: list[int] = []
    rest_t = np.zeros((n_joints, 3), dtype=np.float64)
    rest_r = np.zeros((n_joints, 3, 3), dtype=np.float64)
    for ji, ni in enumerate(joint_nodes):
        n = nodes[ni]
        names.append(n["name"])
        pni = parent_node.get(ni, -1)
        parents.append(node_to_joint.get(pni, -1))
        rest_t[ji] = np.array(n.get("translation", [0.0, 0.0, 0.0]), dtype=np.float64)
        q = np.array(n.get("rotation", [0.0, 0.0, 0.0, 1.0]), dtype=np.float64)
        rest_r[ji] = quat_xyzw_to_mat3(q)

    # Rest model transforms (parents precede children in conditioned rigs; handle general order safely)
    rest_pos = np.zeros((n_joints, 3), dtype=np.float64)
    rest_rot = np.zeros((n_joints, 3, 3), dtype=np.float64)
    done = [False] * n_joints

    def compute(j: int) -> None:
        if done[j]:
            return
        p = parents[j]
        if p < 0:
            rest_pos[j] = rest_t[j]
            rest_rot[j] = rest_r[j]
        else:
            compute(p)
            rest_pos[j] = rest_pos[p] + rest_rot[p] @ rest_t[j]
            rest_rot[j] = rest_rot[p] @ rest_r[j]
        done[j] = True

    for j in range(n_joints):
        compute(j)

    return {
        "joint_nodes": joint_nodes,
        "names": names,
        "name_to_idx": {nm: i for i, nm in enumerate(names)},
        "parents": parents,
        "rest_local_t": rest_t,
        "rest_local_r": rest_r,
        "rest_model_pos": rest_pos,
        "rest_model_rot": rest_rot,
    }


def _default_soma77_tpose() -> np.ndarray:
    """Approximate standard T-pose joint positions (meters, Y-up, +Z-forward) if .npz omits tpose_joints."""
    pos = np.zeros((77, 3), dtype=np.float64)
    idx = {nm: i for i, (nm, _) in enumerate(SOMA77_PARENTS)}
    base = {
        "Hips": (0.0, 0.95, 0.0),
        "Spine1": (0.0, 1.05, 0.0),
        "Spine2": (0.0, 1.17, 0.0),
        "Chest": (0.0, 1.32, 0.0),
        "Neck1": (0.0, 1.48, 0.0),
        "Neck2": (0.0, 1.54, 0.0),
        "Head": (0.0, 1.62, 0.0),
        "HeadEnd": (0.0, 1.76, 0.0),
        "LeftShoulder": (0.05, 1.42, 0.0),
        "LeftArm": (0.18, 1.42, 0.0),
        "LeftForeArm": (0.45, 1.42, 0.0),
        "LeftHand": (0.70, 1.42, 0.0),
        "LeftHandMiddle2": (0.79, 1.42, 0.0),
        "RightShoulder": (-0.05, 1.42, 0.0),
        "RightArm": (-0.18, 1.42, 0.0),
        "RightForeArm": (-0.45, 1.42, 0.0),
        "RightHand": (-0.70, 1.42, 0.0),
        "RightHandMiddle2": (-0.79, 1.42, 0.0),
        "LeftLeg": (0.10, 0.90, 0.0),
        "LeftShin": (0.10, 0.48, 0.0),
        "LeftFoot": (0.10, 0.08, 0.0),
        "LeftToeBase": (0.10, 0.01, 0.13),
        "LeftToeEnd": (0.10, 0.01, 0.19),
        "RightLeg": (-0.10, 0.90, 0.0),
        "RightShin": (-0.10, 0.48, 0.0),
        "RightFoot": (-0.10, 0.08, 0.0),
        "RightToeBase": (-0.10, 0.01, 0.13),
        "RightToeEnd": (-0.10, 0.01, 0.19),
    }
    for nm, xyz in base.items():
        pos[idx[nm]] = xyz
    for side, sgn in (("Left", 1.0), ("Right", -1.0)):
        for fi, zoff in (("Thumb", 0.04), ("Index", 0.025), ("Middle", 0.0), ("Ring", -0.02), ("Pinky", -0.04)):
            steps = ("1", "2", "3", "End") if fi == "Thumb" else ("1", "2", "3", "4", "End")
            for k, st in enumerate(steps):
                nm = f"{side}Hand{fi}{st}"
                if nm in idx:
                    pos[idx[nm]] = (sgn * (0.73 + 0.025 * (k + 1)), 1.42, zoff)
    return pos


def _compute_rest_offsets(
    target_skel: dict[str, Any], soma_names: list[str], soma_tpose: np.ndarray
) -> dict[int, tuple[int, np.ndarray]]:
    """Map target joint idx -> (soma joint idx, Q_t2a 3x3 mapping SOMA T-pose bone frame to target rest frame)."""
    soma_idx = {nm: i for i, nm in enumerate(soma_names)}
    tgt_idx = target_skel["name_to_idx"]
    tgt_pos = target_skel["rest_model_pos"]

    mapping: dict[int, tuple[int, np.ndarray]] = {}
    for t_name, (s_name, s_child, t_child) in TARGET_TO_SOMA.items():
        if t_name not in tgt_idx or s_name not in soma_idx:
            continue
        ti = tgt_idx[t_name]
        si = soma_idx[s_name]
        if s_child and t_child and s_child in soma_idx and t_child in tgt_idx:
            d_soma = soma_tpose[soma_idx[s_child]] - soma_tpose[si]
            d_tgt = tgt_pos[tgt_idx[t_child]] - tgt_pos[ti]
            # Keep torso/pelvis/clavicle gentle; full exact alignment on limbs, hands, fingers, feet.
            if t_name in ("pelvis", "spine_01", "spine_02", "spine_03", "neck_01"):
                q_t2a = np.eye(3, dtype=np.float64)
            else:
                q_t2a = _from_to_rot(d_soma, d_tgt)
        else:
            q_t2a = np.eye(3, dtype=np.float64)
        mapping[ti] = (si, q_t2a)

    # Terminal finger tips inherit their parent phalanx rest offset so fingers curl uniformly.
    for t_name in list(mapping):
        nm = target_skel["names"][t_name]
        if any(nm.startswith(p) for p in ("thumb_03", "index_03", "middle_03", "ring_03", "pinky_03")):
            p = target_skel["parents"][t_name]
            if p in mapping:
                si, _ = mapping[t_name]
                mapping[t_name] = (si, mapping[p][1].copy())
    return mapping


def _fk_target_positions(target_skel: dict[str, Any], local_t: np.ndarray, local_r: np.ndarray) -> np.ndarray:
    """Run forward kinematics on target skeleton: local_t [T, J, 3], local_r [T, J, 3, 3] -> [T, J, 3]."""
    T, J = local_t.shape[0], local_t.shape[1]
    parents = target_skel["parents"]
    pos = np.zeros((T, J, 3), dtype=np.float64)
    rot = np.zeros((T, J, 3, 3), dtype=np.float64)
    for j in range(J):
        p = parents[j]
        if p < 0:
            pos[:, j] = local_t[:, j]
            rot[:, j] = local_r[:, j]
        else:
            pos[:, j] = pos[:, p] + np.einsum("tij,tj->ti", rot[:, p], local_t[:, j])
            rot[:, j] = np.einsum("tij,tjk->tik", rot[:, p], local_r[:, j])
    return pos


def retarget_soma77_to_target(
    npz_data: dict[str, np.ndarray],
    target_skel: dict[str, Any],
    clip_name: str,
    root_motion: str = "split",
    floor_grounding: bool = True,
) -> dict[str, Any]:
    """Retarget one SOMA 77-joint motion dict onto target_skel.

    root_motion:
      - "split": horizontal (x, z) root travel goes to Root, vertical (y) to pelvis (best for walk/run).
      - "pelvis": Root stays at origin and pelvis carries full (x, y, z) offset (best for slip/fall
                  viewed with pose_clip where CharacterAnimator zeroes Root.x/z).
    """
    if "joint_names" in npz_data:
        soma_names = [str(x) for x in npz_data["joint_names"].tolist()]
    else:
        soma_names = [nm for nm, _ in SOMA77_PARENTS]

    if "global_rot_mats" in npz_data:
        R_soma = np.asarray(npz_data["global_rot_mats"], dtype=np.float64)
    elif "std_global_rot_mats" in npz_data:
        R_soma = np.asarray(npz_data["std_global_rot_mats"], dtype=np.float64)
    else:
        raise ValueError("Input .npz must contain 'global_rot_mats' or 'std_global_rot_mats'.")

    if R_soma.ndim != 4 or R_soma.shape[1] != len(soma_names) or R_soma.shape[2:] != (3, 3):
        raise ValueError(f"Unexpected rotation shape {R_soma.shape} for {len(soma_names)} joints.")

    T = R_soma.shape[0]
    fps = float(np.asarray(npz_data.get("fps", [30.0])).reshape(-1)[0])
    root_pos = np.asarray(npz_data["root_positions"], dtype=np.float64)
    if root_pos.shape != (T, 3):
        raise ValueError(f"Unexpected root_positions shape {root_pos.shape}, expected ({T}, 3).")

    soma_tpose = (
        np.asarray(npz_data["neutral_joints"], dtype=np.float64)
        if "neutral_joints" in npz_data
        else (
            np.asarray(npz_data["tpose_joints"], dtype=np.float64)
            if "tpose_joints" in npz_data
            else _default_soma77_tpose()
        )
    )
    if soma_tpose.ndim == 3:
        soma_tpose = soma_tpose[0]

    mapping = _compute_rest_offsets(target_skel, soma_names, soma_tpose)
    n_tgt = len(target_skel["names"])
    parents = target_skel["parents"]
    rest_model_rot = target_skel["rest_model_rot"]
    rest_local_t = target_skel["rest_local_t"]
    rest_local_r = target_skel["rest_local_r"]

    # Compute target model-space rotation for every mapped joint; unmapped joints follow their parent rigidly.
    R_tgt_model = np.zeros((T, n_tgt, 3, 3), dtype=np.float64)
    for j in range(n_tgt):
        if j in mapping:
            si, q_t2a = mapping[j]
            # delta in target model space: R_soma_global[t, si] @ Q_t2a^T, then post-multiply target rest frame
            R_tgt_model[:, j] = np.einsum("tij,kj,kl->til", R_soma[:, si], q_t2a, rest_model_rot[j])
        else:
            p = parents[j]
            if p < 0:
                R_tgt_model[:, j] = rest_model_rot[j][None, :, :]
            else:
                R_tgt_model[:, j] = np.einsum("tij,jk->tik", R_tgt_model[:, p], rest_local_r[j])

    # Convert target model-space rotations to local rotations.
    R_tgt_local = np.zeros((T, n_tgt, 3, 3), dtype=np.float64)
    for j in range(n_tgt):
        p = parents[j]
        if p < 0:
            R_tgt_local[:, j] = R_tgt_model[:, j]
        else:
            R_tgt_local[:, j] = np.einsum("tji,tjk->tik", R_tgt_model[:, p], R_tgt_model[:, j])

    # Height scaling ratio (pelvis-to-foot).
    tgt_idx = target_skel["name_to_idx"]
    soma_idx = {nm: i for i, nm in enumerate(soma_names)}
    tgt_pelvis_y = float(target_skel["rest_model_pos"][tgt_idx["pelvis"], 1])
    soma_pelvis_y = float(soma_tpose[soma_idx["Hips"], 1])
    if soma_pelvis_y < 0.2:
        soma_pelvis_y = float(np.median(root_pos[: max(1, min(10, T)), 1]))
    height_scale = tgt_pelvis_y / max(soma_pelvis_y, 0.3)

    local_t = np.broadcast_to(rest_local_t[None, :, :], (T, n_tgt, 3)).copy()
    root_j = tgt_idx.get("Root", 0)
    pelvis_j = tgt_idx["pelvis"]

    dx = (root_pos[:, 0] - root_pos[0, 0]) * height_scale
    dz = (root_pos[:, 2] - root_pos[0, 2]) * height_scale
    py = root_pos[:, 1] * height_scale

    if root_motion == "pelvis":
        local_t[:, root_j, :] = rest_local_t[root_j]
        local_t[:, pelvis_j, 0] = rest_local_t[pelvis_j, 0] + dx
        local_t[:, pelvis_j, 1] = py
        local_t[:, pelvis_j, 2] = rest_local_t[pelvis_j, 2] + dz
    else:
        local_t[:, root_j, 0] = dx
        local_t[:, root_j, 1] = 0.0
        local_t[:, root_j, 2] = dz
        local_t[:, pelvis_j, 0] = rest_local_t[pelvis_j, 0]
        local_t[:, pelvis_j, 1] = py
        local_t[:, pelvis_j, 2] = rest_local_t[pelvis_j, 2]

    # Grounding calibration: shift pelvis vertically by a constant offset based on lowest foot joint,
    # then softly prevent body penetration below y = 0 during falls.
    fk_pos = _fk_target_positions(target_skel, local_t, R_tgt_local)
    foot_ids = [tgt_idx[nm] for nm in ("ball_l", "ball_r", "foot_l", "foot_r") if nm in tgt_idx]
    body_ids = [
        tgt_idx[nm]
        for nm in (
            "pelvis", "spine_01", "spine_02", "spine_03", "head",
            "upperarm_l", "upperarm_r", "lowerarm_l", "lowerarm_r", "hand_l", "hand_r",
            "calf_l", "calf_r", "foot_l", "foot_r", "ball_l", "ball_r",
        )
        if nm in tgt_idx
    ]
    ground_shift = 0.0
    if floor_grounding and foot_ids:
        # Use 10th percentile of lowest foot height across the clip so standing/walking sits on y=0.
        min_foot_per_frame = np.min(fk_pos[:, foot_ids, 1], axis=1)
        ref_y = float(np.percentile(min_foot_per_frame, 10.0))
        ground_shift = -ref_y
        local_t[:, pelvis_j, 1] += ground_shift
        fk_pos = _fk_target_positions(target_skel, local_t, R_tgt_local)
        if body_ids:
            # Clamp extreme floor penetration (> 1 cm below ground) per frame (e.g. rolling/fall impact).
            min_body = np.min(fk_pos[:, body_ids, 1], axis=1)
            pen = np.maximum(0.0, -0.01 - min_body)
            local_t[:, pelvis_j, 1] += pen
            fk_pos = _fk_target_positions(target_skel, local_t, R_tgt_local)

    # Convert local rotations to hemisphere-continuous quaternions [x, y, z, w].
    quats = np.zeros((T, n_tgt, 4), dtype=np.float32)
    animated_rot_joints = sorted(mapping.keys())
    for j in range(n_tgt):
        prev = None
        for t in range(T):
            q = mat3_to_quat_xyzw(R_tgt_local[t, j])
            if prev is not None and float(np.dot(prev, q)) < 0.0:
                q = -q
            quats[t, j] = q.astype(np.float32)
            prev = q

    # Compute locomotion metadata for CharacterDesc.
    horiz = np.stack([dx, dz], axis=-1)
    step_d = np.linalg.norm(np.diff(horiz, axis=0), axis=-1) if T > 1 else np.zeros((0,), dtype=np.float64)
    cum_dist = np.concatenate([[0.0], np.cumsum(step_d)])
    duration = max((T - 1) / fps, 1e-4)
    speed_mps = float(cum_dist[-1] / duration) if T > 1 else 0.0

    contacts_out: list[list[list[float]]] = [[], []]
    if "foot_contacts" in npz_data:
        fc = np.asarray(npz_data["foot_contacts"], dtype=np.float64)
        # somaskel77 foot_contacts: [L_heel, L_toe, L_toe_end, R_heel, R_toe, R_toe_end]
        if fc.ndim == 2 and fc.shape[0] == T and fc.shape[1] >= 4:
            left_c = (fc[:, 0] > 0.5) | (fc[:, 1] > 0.5)
            right_c = (fc[:, 3] > 0.5) | (fc[:, 4] > 0.5) if fc.shape[1] >= 6 else ((fc[:, 2] > 0.5) | (fc[:, 3] > 0.5))
            for side_i, mask in enumerate((left_c, right_c)):
                in_span = False
                t0 = 0.0
                for t in range(T):
                    if mask[t] and not in_span:
                        t0 = t / fps
                        in_span = True
                    elif not mask[t] and in_span:
                        contacts_out[side_i].append([round(t0, 4), round((t - 1) / fps, 4)])
                        in_span = False
                if in_span:
                    contacts_out[side_i].append([round(t0, 4), round((T - 1) / fps, 4)])

    times = (np.arange(T, dtype=np.float32) / np.float32(fps))
    return {
        "name": clip_name,
        "fps": fps,
        "frames": T,
        "duration_s": float(times[-1]) if T > 0 else 0.0,
        "times": times,
        "local_t": local_t.astype(np.float32),
        "quats": quats,
        "animated_rot_joints": animated_rot_joints,
        "animated_trans_joints": [root_j, pelvis_j] if root_j != pelvis_j else [pelvis_j],
        "fk_positions": fk_pos.astype(np.float32),
        "height_scale": round(height_scale, 4),
        "ground_shift_m": round(ground_shift, 4),
        "mapped_joints": len(mapping),
        "locomotion": {
            "clip": clip_name,
            "fps": fps,
            "speed_mps": round(speed_mps, 4),
            "distance_m": [round(float(d), 5) for d in cum_dist],
            "contacts": contacts_out,
        },
        "stats": {
            "min_body_y_m": round(float(np.min(fk_pos[:, body_ids, 1])), 4) if body_ids else 0.0,
            "min_pelvis_y_m": round(float(np.min(fk_pos[:, pelvis_j, 1])), 4),
            "max_pelvis_y_m": round(float(np.max(fk_pos[:, pelvis_j, 1])), 4),
            "total_horiz_travel_m": round(float(cum_dist[-1]), 4),
            "mean_speed_mps": round(speed_mps, 4),
        },
    }


def _append_accessor(
    gltf: dict[str, Any],
    bin_buf: bytearray,
    arr: np.ndarray,
    accessor_type: str,
    include_minmax: bool = False,
) -> int:
    pad = (-len(bin_buf)) % 4
    if pad:
        bin_buf.extend(b"\x00" * pad)
    raw = np.ascontiguousarray(arr, dtype=np.float32).tobytes()
    byte_offset = len(bin_buf)
    bin_buf.extend(raw)

    bvs = gltf.setdefault("bufferViews", [])
    bv_idx = len(bvs)
    bvs.append({"buffer": 0, "byteOffset": byte_offset, "byteLength": len(raw)})

    accs = gltf.setdefault("accessors", [])
    acc_idx = len(accs)
    acc: dict[str, Any] = {
        "bufferView": bv_idx,
        "componentType": 5126,  # FLOAT
        "count": int(arr.shape[0]),
        "type": accessor_type,
    }
    if include_minmax:
        a = np.asarray(arr, dtype=np.float32)
        if a.ndim == 1:
            acc["min"] = [float(np.min(a))]
            acc["max"] = [float(np.max(a))]
        else:
            acc["min"] = [float(v) for v in np.min(a, axis=0)]
            acc["max"] = [float(v) for v in np.max(a, axis=0)]
    accs.append(acc)
    return acc_idx


def append_clip_to_gltf(gltf: dict[str, Any], bin_buf: bytearray, target_skel: dict[str, Any], clip: dict[str, Any]) -> None:
    """Append (or replace by name) a retargeted clip into gltf['animations']."""
    anims = gltf.setdefault("animations", [])
    anims[:] = [a for a in anims if a.get("name") != clip["name"]]

    time_acc = _append_accessor(gltf, bin_buf, clip["times"], "SCALAR", include_minmax=True)
    samplers: list[dict[str, Any]] = []
    channels: list[dict[str, Any]] = []
    joint_nodes = target_skel["joint_nodes"]

    for j in clip["animated_trans_joints"]:
        out_acc = _append_accessor(gltf, bin_buf, clip["local_t"][:, j, :], "VEC3")
        s_idx = len(samplers)
        samplers.append({"input": time_acc, "interpolation": "LINEAR", "output": out_acc})
        channels.append({"sampler": s_idx, "target": {"node": joint_nodes[j], "path": "translation"}})

    for j in clip["animated_rot_joints"]:
        out_acc = _append_accessor(gltf, bin_buf, clip["quats"][:, j, :], "VEC4")
        s_idx = len(samplers)
        samplers.append({"input": time_acc, "interpolation": "LINEAR", "output": out_acc})
        channels.append({"sampler": s_idx, "target": {"node": joint_nodes[j], "path": "rotation"}})

    anims.append({"name": clip["name"], "samplers": samplers, "channels": channels})


def bake_clips_into_character(
    base_character_json: Path,
    clip_specs: list[tuple[str, Path, str]],
    out_character_json: Path,
    out_glb: Path | None = None,
) -> dict[str, Any]:
    """Load base conditioned character, append all retargeted SOMA77 clips, write output GLB + .character.json."""
    desc = json.loads(base_character_json.read_text(encoding="utf-8"))
    base_glb = base_character_json.parent / desc["rig"]
    gltf, bin_buf = read_glb(base_glb)
    target_skel = extract_target_skeleton(gltf)

    out_character_json.parent.mkdir(parents=True, exist_ok=True)
    if out_glb is None:
        out_glb = out_character_json.with_name(out_character_json.name.replace(".character.json", "") + ".glb")

    reports: list[dict[str, Any]] = []
    loco_list = list(desc.get("locomotion", []))
    for clip_name, npz_path, root_mode in clip_specs:
        with np.load(npz_path, allow_pickle=False) as z:
            npz_dict = {k: z[k] for k in z.files}
        clip = retarget_soma77_to_target(npz_dict, target_skel, clip_name=clip_name, root_motion=root_mode)
        append_clip_to_gltf(gltf, bin_buf, target_skel, clip)
        loco_list = [l for l in loco_list if l.get("clip") != clip_name]
        loco_list.append(clip["locomotion"])
        reports.append(
            {
                "clip": clip_name,
                "source_npz": str(npz_path),
                "root_motion": root_mode,
                "frames": clip["frames"],
                "fps": clip["fps"],
                "duration_s": round(clip["duration_s"], 3),
                "mapped_joints": clip["mapped_joints"],
                "height_scale": clip["height_scale"],
                "ground_shift_m": clip["ground_shift_m"],
                "stats": clip["stats"],
            }
        )

    write_glb(out_glb, gltf, bin_buf)
    desc["rig"] = out_glb.name
    desc["locomotion"] = loco_list
    out_character_json.write_text(json.dumps(desc, indent=3, ensure_ascii=False), encoding="utf-8")
    # Provenance for the release gate: `yunreal_cli pak cook` refuses these if pack:motion is not releasable.
    for product in (out_glb, out_character_json):
        product.with_name(product.name + ".ai.json").write_text(json.dumps({"ai_packs": ["motion"]}) + "\n", encoding="utf-8")

    return {
        "base_character": str(base_character_json),
        "out_character": str(out_character_json),
        "out_glb": str(out_glb),
        "out_glb_bytes": out_glb.stat().st_size,
        "target_joints": len(target_skel["names"]),
        "total_clips_in_glb": len(gltf.get("animations", [])),
        "baked_clips": reports,
    }


def parse_args(argv=None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--character", required=True, help="Base Character Conditioner .character.json")
    ap.add_argument(
        "--clip",
        action="append",
        required=True,
        help="Clip spec: <name>=<somaskel77.npz>[:split|pelvis] (repeatable)",
    )
    ap.add_argument("--out-character", required=True, help="Output .character.json path")
    ap.add_argument("--out-glb", default="", help="Optional output .glb path (default next to out-character)")
    ap.add_argument("--report", default="", help="Optional JSON report path")
    return ap.parse_args(argv)


def main(argv=None) -> int:
    a = parse_args(argv)
    specs: list[tuple[str, Path, str]] = []
    for item in a.clip:
        if "=" not in item:
            print(f"Invalid --clip '{item}', expected name=path[:split|pelvis]", file=sys.stderr)
            return 2
        name, rest = item.split("=", 1)
        root_mode = "split"
        if rest.endswith(":split"):
            rest, root_mode = rest[:-6], "split"
        elif rest.endswith(":pelvis"):
            rest, root_mode = rest[:-7], "pelvis"
        specs.append((name.strip(), Path(rest.strip()), root_mode))

    rep = bake_clips_into_character(
        Path(a.character),
        specs,
        Path(a.out_character),
        Path(a.out_glb) if a.out_glb else None,
    )
    if a.report:
        Path(a.report).parent.mkdir(parents=True, exist_ok=True)
        Path(a.report).write_text(json.dumps(rep, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(rep, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
