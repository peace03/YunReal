"""Meta Momentum Human Rig (MHR) evaluated with NumPy alone (Phase J-2, pack:body).

Adapted from facebookresearch/MHR v1.2.2 (commit 137525d1f27011afe65e475b9b3071518d43f954),
mhr/_torch_rig.py and mhr/_rig_schema.py:
  Copyright (c) Meta Platforms, Inc. and affiliates.
  Licensed under the Apache License, Version 2.0; see THIRD_PARTY_LICENSES.md.
Changes: PyTorch -> NumPy, one body per call, no batching or autograd, no pose or face input
except where stated, assets read straight from the release zip files.

Units are centimetres, Y up, facing +Z, as upstream.
"""
from __future__ import annotations

import io
import os
import zipfile

import numpy as np

SCHEMA_VERSION = 1
LODS = (1, 3)  # pinned in packs/packs.json
NUM_IDENTITY = 45  # 20 body, 20 head, 5 hand
NUM_BODY_IDENTITY = 20
PARAMS_PER_JOINT = 7


def default_model_dir() -> str:
    root = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", "."), "YunReal", "models")
    return os.path.join(root, "mhr-v1.2.2")


def _load_npz(folder: str, archive: str, member: str, names) -> dict:
    """Only `names` are read: the pose correctives (96 % of a LOD file) stay in the archive. The first
    read has to decompress past them (about 15 s for LOD 1), so the arrays are kept in a small local
    cache next to the archive, named after the member's CRC-32."""
    path = os.path.join(folder, archive)
    if not os.path.isfile(path):
        raise FileNotFoundError(f"{path} is missing. Run: yunreal setup --packs body")
    with zipfile.ZipFile(path) as outer:
        cache = os.path.join(folder, f"{archive[:-4]}.{outer.getinfo(member).CRC:08x}.cache.npz")
        if os.path.isfile(cache):
            with np.load(cache, allow_pickle=False) as c:
                if set(names) <= set(c.files):
                    return {n: c[n] for n in names}
        out = {}
        with outer.open(member) as raw, zipfile.ZipFile(raw) as npz:
            for info in sorted((i for i in npz.infolist() if i.filename[:-4] in names), key=lambda i: i.header_offset):
                out[info.filename[:-4]] = np.lib.format.read_array(io.BytesIO(npz.read(info)), allow_pickle=False)
    missing = sorted(set(names) - set(out))
    if missing:
        raise ValueError(f"{archive}: missing arrays {missing}")
    tmp = f"{cache}.{os.getpid()}.tmp.npz"
    np.savez(tmp, **out)
    os.replace(tmp, cache)
    return out


def quat_mul(a, b):
    ax, ay, az, aw = np.moveaxis(a, -1, 0)
    bx, by, bz, bw = np.moveaxis(b, -1, 0)
    return np.stack([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz], -1)


def quat_rotate(q, v):
    t = 2.0 * np.cross(q[..., :3], v)
    return v + q[..., 3:] * t + np.cross(q[..., :3], t)


def euler_xyz_quat(e):
    (sr, sp, sy), (cr, cp, cy) = np.moveaxis(np.sin(e * 0.5), -1, 0), np.moveaxis(np.cos(e * 0.5), -1, 0)
    return np.stack([sr * cp * cy - cr * sp * sy, cr * sp * cy + sr * cp * sy,
                     cr * cp * sy - sr * sp * cy, cr * cp * cy + sr * sp * sy], -1)


def _unit(q):
    return q / np.linalg.norm(q, axis=-1, keepdims=True)


class MhrRig:
    def __init__(self, rig: dict, lod: dict):
        for d in (rig, lod):
            if int(d["schema_version"][0]) != SCHEMA_VERSION:
                raise ValueError("unsupported MHR asset schema")
        self.joint_names = [str(n) for n in rig["joint_names"]]
        self.parents = rig["joint_parents"].astype(int)
        self.offsets = rig["joint_offsets"].astype(float)
        self.prerotations = _unit(rig["joint_prerotations"].astype(float))
        self.inverse_bind = rig["inverse_bind_pose"].astype(float)
        self.parameter_names = [str(n) for n in rig["parameter_names"]]
        self.transform = rig["parameter_transform"].astype(float)
        self.limits = {}
        for i, p in enumerate(rig["limit_parameter_index"]):
            self.limits[self.parameter_names[int(p)]] = (float(rig["limit_min"][i]), float(rig["limit_max"][i]))
        self.base_shape = lod["base_shape"].astype(float)
        self.shape_vectors = lod["shape_vectors"][:NUM_IDENTITY].astype(float)
        self.faces = lod["faces"].astype(int)
        # Largest weights first; slots that are empty for every vertex are dropped (8 stored, 4 used).
        order = np.argsort(-lod["skin_weights"], axis=1, kind="stable")
        self.skin_indices = np.take_along_axis(lod["skin_indices"], order, 1).astype(int)
        self.skin_weights = np.take_along_axis(lod["skin_weights"], order, 1).astype(float)
        used = int((self.skin_weights > 0).any(0).sum())
        self.skin_indices, self.skin_weights = self.skin_indices[:, :used], self.skin_weights[:, :used]
        nj = len(self.joint_names)
        if self.transform.shape[0] != nj * PARAMS_PER_JOINT or self.skin_indices.max() >= nj or self.faces.max() >= len(self.base_shape):
            raise ValueError("inconsistent MHR assets")

    @classmethod
    def load(cls, folder: str | None = None, lod: int = 1) -> "MhrRig":
        folder = folder or default_model_dir()
        rig = _load_npz(folder, "mhr-assets-v1-common.zip", "rig.npz", {
            "schema_version", "joint_names", "joint_parents", "joint_offsets", "joint_prerotations", "inverse_bind_pose",
            "parameter_names", "parameter_transform", "limit_min", "limit_max", "limit_parameter_index"})
        data = _load_npz(folder, f"mhr-assets-v1-lod{lod}.zip", f"lod{lod}.npz", {
            "schema_version", "base_shape", "shape_vectors", "faces", "skin_indices", "skin_weights"})
        return cls(rig, data)

    def skeleton(self, params: dict):
        """World translation (cm), rotation (xyzw) and scale of every joint for named model parameters."""
        theta = np.zeros(self.transform.shape[1])
        for name, value in params.items():
            theta[self.parameter_names.index(name)] = value
        jp = (self.transform @ theta).reshape(-1, PARAMS_PER_JOINT)
        t = jp[:, :3] + self.offsets
        q = quat_mul(self.prerotations, euler_xyz_quat(jp[:, 3:6]))
        s = np.exp2(jp[:, 6])
        for j, p in enumerate(self.parents):
            if p >= 0:
                t[j] = t[p] + s[p] * quat_rotate(q[p], t[j])
                q[j] = quat_mul(q[p], q[j])
                s[j] *= s[p]
        return t, _unit(q), s

    def rest(self, identity=None):
        if identity is None:
            return self.base_shape
        identity = np.asarray(identity, float)
        return self.base_shape + np.tensordot(identity, self.shape_vectors[:len(identity)], 1)

    def skin_matrices(self, params: dict | None = None):
        """Per joint: 3x3 matrix and translation from the rest shape to the pose, plus skeleton()'s t and q."""
        t, q, s = self.skeleton(params or {})
        ib = self.inverse_bind
        jt = t + s[:, None] * quat_rotate(q, ib[:, :3])
        jq = quat_mul(q, _unit(ib[:, 3:7]))
        js = s * ib[:, 7]
        # Rotation matrices: columns are the rotated axes.
        m = np.stack([quat_rotate(jq, np.broadcast_to(a, (len(jq), 3))) for a in np.eye(3)], -1) * js[:, None, None]
        return m, jt, t, q

    def body(self, identity=None, params: dict | None = None, offsets=None):
        """(vertices, joint positions) in cm. Pose correctives only when their rest-shape `offsets` are given."""
        rest = self.rest(identity) if offsets is None else self.rest(identity) + offsets
        m, jt, t, _ = self.skin_matrices(params)
        idx, w = self.skin_indices, self.skin_weights
        out = np.zeros_like(rest)
        for k in range(idx.shape[1]):
            j = idx[:, k]
            out += w[:, k:k + 1] * (np.einsum("nij,nj->ni", m[j], rest) + jt[j])
        return out, t
