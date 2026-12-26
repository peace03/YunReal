"""MHR pose correctives baked for one body and the engine skeleton (Phase J-2b, pack:body). NumPy only.

Network after facebookresearch/MHR v1.2.2 (commit 137525d1f27011afe65e475b9b3071518d43f954), mhr/_torch_rig.py:
  Copyright (c) Meta Platforms, Inc. and affiliates.
  Licensed under the Apache License, Version 2.0; see THIRD_PARTY_LICENSES.md.
Changes: evaluated sparsely, inputs reduced to the joints the engine animates, shapes of LOD 1 carried to
the other LODs by barycentric coordinates, offsets turned into the body's own bind pose.

offset(v) = sum_u relu(sum_f W[u, f] * feature[f]) * shape[u, v]; features = first two columns of each joint's
local rotation minus the identity. The file (<name>.correctives.bin) is read by engine/animation/src/pose_correctives.cpp.
"""
from __future__ import annotations

import io
import os
import struct
import zipfile

import numpy as np

from mhr_rig import PARAMS_PER_JOINT, euler_xyz_quat, quat_mul, quat_rotate

FREE, HINGE, TWIST, AFTER_TWIST, SHARE = range(5)  # PoseCorrectives::SlotKind
REFERENCE_LOD = 1
MIN_OFFSET_CM = 0.003  # smaller shape entries are dropped
_CONJ = np.array([-1.0, -1.0, -1.0, 1.0])


def load_network(folder: str):
    """((unit, feature) index pairs, weights) of the sparse input layer."""
    with zipfile.ZipFile(os.path.join(folder, "mhr-assets-v1-common.zip")) as z, \
            np.load(io.BytesIO(z.read("rig.npz")), allow_pickle=False) as n:
        return n["0.sparse_indices"].astype(int), n["0.sparse_weight"].astype(float)


def load_shapes(folder: str, lod: int):
    """Non-zero corrective shape entries (unit, vertex, offset cm); 96 % of the dense array is zero."""
    archive, member = f"mhr-assets-v1-lod{lod}.zip", f"lod{lod}.npz"
    path = os.path.join(folder, archive)
    if not os.path.isfile(path):
        raise FileNotFoundError(f"{path} is missing. Run: yunreal setup --packs body")
    with zipfile.ZipFile(path) as outer:
        cache = os.path.join(folder, f"{archive[:-4]}.{outer.getinfo(member).CRC:08x}.correctives.npz")
        if not os.path.isfile(cache):
            with outer.open(member) as raw, zipfile.ZipFile(raw) as npz:
                dense = np.lib.format.read_array(io.BytesIO(npz.read("corrective_blendshapes.npy")), allow_pickle=False)
            u, v = np.nonzero(np.abs(dense).max(2) > 0)
            tmp = f"{cache}.{os.getpid()}.tmp.npz"
            np.savez(tmp, unit=u.astype(np.int32), vertex=v.astype(np.int32), offset=dense[u, v].astype(np.float32),
                     size=np.array(dense.shape[:2]))
            os.replace(tmp, cache)
    with np.load(cache, allow_pickle=False) as c:
        return c["unit"].astype(int), c["vertex"].astype(int), c["offset"].astype(float), tuple(int(x) for x in c["size"])


def closest_points(points, verts, faces, face_ok=None, nearest: int = 48):
    """(face, barycentric, distance) of the closest surface point; candidates = faces with the nearest centres.
    face_ok = (point labels, face labels): only faces with the point's label."""
    tri = verts[faces]
    centre = tri.mean(1)
    out_f, out_b, out_d = np.zeros(len(points), int), np.zeros((len(points), 3)), np.zeros(len(points))
    k = min(nearest, len(faces))
    for s in range(0, len(points), 256):
        p = points[s:s + 256]
        d2 = ((p[:, None] - centre[None]) ** 2).sum(2)
        if face_ok is not None:
            d2 = np.where(face_ok[0][s:s + 256, None] == face_ok[1][None], d2, np.inf)
        cand = np.argpartition(d2, k - 1, 1)[:, :k]
        bary = _closest_bary(p[:, None], tri[cand])
        q = np.einsum("ijk,ijkl->ijl", bary, tri[cand])
        dist = np.sqrt(((q - p[:, None]) ** 2).sum(2))
        if face_ok is not None:
            dist = np.where(np.isfinite(np.take_along_axis(d2, cand, 1)), dist, np.inf)
        b = dist.argmin(1)
        r = np.arange(len(p))
        out_f[s:s + 256], out_b[s:s + 256], out_d[s:s + 256] = cand[r, b], bary[r, b], dist[r, b]
    return out_f, out_b, out_d


def _closest_bary(p, t):
    a, ab, ac = t[..., 0, :], t[..., 1, :] - t[..., 0, :], t[..., 2, :] - t[..., 0, :]
    ap = p - a
    d00, d01, d11 = (ab * ab).sum(-1), (ab * ac).sum(-1), (ac * ac).sum(-1)
    d20, d21 = (ap * ab).sum(-1), (ap * ac).sum(-1)
    den = np.maximum(d00 * d11 - d01 * d01, 1e-18)
    v, w = (d11 * d20 - d01 * d21) / den, (d00 * d21 - d01 * d20) / den
    best = np.stack([1 - v - w, v, w], -1)
    outside = (best < 0).any(-1)
    # Outside the triangle: the closest point of the three edges.
    e = [np.clip(d20 / np.maximum(d00, 1e-18), 0, 1), np.clip(d21 / np.maximum(d11, 1e-18), 0, 1)]
    bc = ac - ab
    e.append(np.clip(((ap - ab) * bc).sum(-1) / np.maximum((bc * bc).sum(-1), 1e-18), 0, 1))
    z = np.zeros_like(v)
    edges = np.stack([np.stack([1 - e[0], e[0], z], -1), np.stack([1 - e[1], z, e[1]], -1), np.stack([z, 1 - e[2], e[2]], -1)], -2)
    q = np.einsum("...ek,...kl->...el", edges, np.stack([np.zeros_like(ab), ab, ac], -2))
    pick = ((q - ap[..., None, :]) ** 2).sum(-1).argmin(-1)
    edge = np.take_along_axis(edges, pick[..., None, None], -2)[..., 0, :]
    return np.where(outside[..., None], edge, best)


def transfer(shapes, bary_faces, bary, faces, vertices: int):
    """Carries sparse shapes to other vertices: new vertex = barycentric mix of one reference triangle."""
    unit, vertex, offset, size = shapes
    order = np.argsort(vertex, kind="stable")
    start = np.searchsorted(vertex[order], np.arange(size[1] + 1))
    us, vs, ds = [], [], []
    for corner in range(3):
        src = faces[bary_faces, corner]
        n = start[src + 1] - start[src]
        idx = order[np.repeat(start[src] - np.concatenate([[0], np.cumsum(n)[:-1]]), n) + np.arange(n.sum())]
        us.append(unit[idx])
        vs.append(np.repeat(np.arange(vertices), n))
        ds.append(offset[idx] * np.repeat(bary[:, corner], n)[:, None])
    key = np.concatenate(us) * vertices + np.concatenate(vs)
    uniq, inv = np.unique(key, return_inverse=True)
    out = np.zeros((len(uniq), 3))
    np.add.at(out, inv.ravel(), np.concatenate(ds))
    return uniq // vertices, uniq % vertices, out, (size[0], vertices)


def full_offsets(rig, network, shapes, params: dict):
    """Reference: offsets (cm, rest-shape space) of the whole network for named MHR parameters."""
    theta = np.zeros(rig.transform.shape[1])
    for name, value in params.items():
        theta[rig.parameter_names.index(name)] = value
    q = euler_xyz_quat((rig.transform @ theta).reshape(-1, PARAMS_PER_JOINT)[2:, 3:6])
    return apply_units(network, shapes, sixd(q).ravel())


def sixd(q):
    x = quat_rotate(q, np.broadcast_to([1.0, 0, 0], q.shape[:-1] + (3,)))
    y = quat_rotate(q, np.broadcast_to([0, 1.0, 0], q.shape[:-1] + (3,)))
    return np.concatenate([x - [1.0, 0, 0], y - [0, 1.0, 0]], -1)


def apply_units(network, shapes, features):
    (rows, cols), weight = network
    unit, vertex, offset, size = shapes
    h = np.maximum(np.bincount(rows, weight * features[cols], size[0]), 0.0)
    out = np.zeros((size[1], 3))
    np.add.at(out, vertex, offset * h[unit][:, None])
    return out


def slots(rig, engine_joints, params: dict):
    """Rotation inputs the engine can supply. Each has a kind, engine joint and parent, source slot, factor and
    the quaternions a, b with E = a^-1 * (R_parent^-1 * R_joint) * b (R = engine rotation since the bind pose)."""
    at = {n: i for i, n in enumerate(rig.joint_names)}
    index = {name: i for i, (name, _, _) in enumerate(engine_joints)}
    _, _, t, q = rig.skin_matrices(params)
    out, by_mhr = [], {}

    def add(mhr, kind, joint, parent, source=-1, factor=0.0, a=None, b=None):
        by_mhr[mhr] = len(out)
        ident = np.array([0.0, 0, 0, 1])
        out.append({"mhr": at[mhr], "kind": kind, "joint": joint, "parent": parent, "source": source, "factor": factor,
                    "a": ident if a is None else a, "b": ident if b is None else b})

    def bind(j):
        return quat_mul(q[rig.parents[j]], rig.prerotations[j]), q[j]

    for name, parent, mhr in engine_joints:
        if not mhr or mhr == "root" or mhr.endswith("_eye"):
            continue
        j, p = index[name], index[parent]
        side, _, part = mhr.partition("_")
        if part == "wrist":  # the engine hand carries the forearm roll and the wrist bend
            a, _ = bind(at[f"{side}_wrist_twist"])
            add(f"{side}_wrist_twist", TWIST, j, p, a=a, b=q[at[mhr]])
            add(mhr, AFTER_TWIST, j, p, by_mhr[f"{side}_wrist_twist"], a=a, b=q[at[mhr]])
            continue
        if part == "foot":  # one ankle joint in the engine: MHR bends it at the talocrural joint
            mhr = f"{side}_talocrural"
        a, b = bind(at[mhr])
        flex = part in ("lowarm", "lowleg")
        hinge = flex or (part[-1] in "23" and part[:-1] in ("pinky", "ring", "middle", "index", "thumb"))
        factor = 0.0
        if flex:  # sign of the anatomical flexion: the wrist nears the shoulder, the shin goes back
            here = at[mhr]
            bone = t[at[f"{side}_{'wrist' if part == 'lowarm' else 'foot'}"]] - t[here]
            spin = quat_mul(quat_mul(q[here], euler_xyz_quat(np.array([0.0, 0, 0.5]))), q[here] * _CONJ)
            before, after = bone, quat_rotate(spin, bone)
            upper = t[here] - t[rig.parents[here]]
            factor = np.sign((before - after) @ upper) if part == "lowarm" else np.sign((before - after)[2])
        add(mhr, HINGE if hinge else FREE, j, p, factor=factor, a=a, b=b)
    # Helper joints MHR rolls by a fixed share of a bone's twist parameter.
    for i, name in enumerate(rig.joint_names):
        if not name.endswith("_proc"):
            continue
        col = np.nonzero(rig.transform[i * 7 + 3])[0]
        if len(col) != 1:
            continue
        source = {"uparm_twist": "uparm", "upleg_twist": "upleg", "lowarm_twist": "wrist_twist", "neck_twist": "neck"}
        param = rig.parameter_names[col[0]]
        side = "c" if param == "neck_twist" else param[0]
        mhr = source.get(param if side == "c" else param[2:])
        if mhr:
            add(name, SHARE, -1, -1, by_mhr[f"{side}_{mhr}"], float(rig.transform[i * 7 + 3, col[0]]))
    return out


def bake(rig, engine_joints, params, network, shapes, min_offset=MIN_OFFSET_CM) -> dict:
    """Arrays of one .correctives.bin: offsets in cm in the bind pose of the body `params` describes."""
    used = slots(rig, engine_joints, params)
    place = {s["mhr"]: i for i, s in enumerate(used)}
    (rows, cols), weight = network
    slot = np.array([place.get(c // 6 + 2, -1) for c in range(750)])[cols]
    keep = slot >= 0
    rows, feature, weight = rows[keep], slot[keep] * 6 + cols[keep] % 6, weight[keep]
    unit, vertex, offset, size = shapes
    # Bone scales and the bind rotation, blended like the skin, turn rest-shape offsets into bind-pose offsets.
    m, _, _, _ = rig.skin_matrices(params)
    blend = np.einsum("nk,nkij->nij", rig.skin_weights, m[rig.skin_indices])
    offset = np.einsum("nij,nj->ni", blend[vertex], offset)
    big = np.abs(offset).max(1) > min_offset
    unit, vertex, offset = unit[big], vertex[big], offset[big]
    live = np.intersect1d(np.unique(rows), np.unique(unit))
    remap = np.full(size[0], -1)
    remap[live] = np.arange(len(live))
    lk, en = remap[rows] >= 0, remap[unit] >= 0
    lo = np.argsort(remap[rows[lk]], kind="stable")
    eo = np.lexsort((vertex[en], remap[unit[en]]))
    counts = np.arange(len(live) + 1)
    lr, er = remap[rows[lk]][lo], remap[unit[en]][eo]
    return {"vertices": size[1], "slots": used, "link_begin": np.searchsorted(lr, counts), "link_feature": feature[lk][lo],
            "link_weight": weight[lk][lo], "entry_begin": np.searchsorted(er, counts), "entry_vertex": vertex[en][eo],
            "entry_offset": offset[en][eo]}


def write(path: str, b: dict) -> None:
    with open(path, "wb") as f:
        f.write(struct.pack("<4s6I", b"YRPC", 1, b["vertices"], len(b["slots"]), len(b["link_begin"]) - 1,
                            len(b["link_feature"]), len(b["entry_vertex"])))
        for s in b["slots"]:
            f.write(struct.pack("<Iiiif4f4f", s["kind"], s["joint"], s["parent"], s["source"], s["factor"], *s["a"], *s["b"]))
        for key, kind in (("link_begin", "<u4"), ("link_feature", "<u4"), ("link_weight", "<f4"), ("entry_begin", "<u4"),
                          ("entry_vertex", "<u4"), ("entry_offset", "<f4")):
            f.write(np.ascontiguousarray(b[key]).astype(kind).tobytes())


def _twist(m):
    """Roll about x of R = Rz Ry Rx (rows, columns); fades to the swing-twist angle near the ry = 90 deg singularity."""
    c = np.hypot(m[2, 1], m[2, 2])
    euler = np.arctan2(m[2, 1], m[2, 2])
    st = 2.0 * np.arctan2(m[2, 1] - m[1, 2], 1.0 + np.trace(m))
    st = (st + np.pi) % (2 * np.pi) - np.pi
    w = np.clip((c - 0.17) / 0.33, 0, 1)
    w = w * w * (3 - 2 * w)
    return st + w * ((euler - st + np.pi) % (2 * np.pi) - np.pi)


def _matrix(q):
    return np.stack([quat_rotate(q, a) for a in np.eye(3)], -1)


def slot_rotations(b: dict, rotations):
    """E matrix of every slot for engine joint rotations since the bind pose (xyzw). The C++ evaluator does the same."""
    out = []

    def rx(t):
        return np.array([[1, 0, 0], [0, np.cos(t), -np.sin(t)], [0, np.sin(t), np.cos(t)]])
    for s in b["slots"]:
        if s["kind"] != SHARE:
            rel = quat_mul(rotations[s["parent"]] * _CONJ, rotations[s["joint"]])
            e = _matrix(quat_mul(quat_mul(s["a"] * _CONJ, rel), s["b"]))
        if s["kind"] == HINGE:
            t = np.arccos(np.clip(e[0, 0], -1, 1)) * (s["factor"] or (1.0 if e[1, 0] >= 0 else -1.0))
            e = np.array([[np.cos(t), -np.sin(t), 0], [np.sin(t), np.cos(t), 0], [0, 0, 1]])
        elif s["kind"] == TWIST:  # R = Rx Rz Ry: the roll reads straight from the second column
            e = rx(np.arctan2(e[2, 1], e[1, 1]))
        elif s["kind"] == AFTER_TWIST:
            e = out[s["source"]].T @ e
        elif s["kind"] == SHARE:
            e = rx(s["factor"] * _twist(out[s["source"]]))
        out.append(e)
    return out


def evaluate(b: dict, rotations):
    e = slot_rotations(b, rotations)
    f = np.concatenate([np.concatenate([x[:, 0] - [1, 0, 0], x[:, 1] - [0, 1, 0]]) for x in e])
    units = len(b["link_begin"]) - 1
    lu = np.repeat(np.arange(units), np.diff(b["link_begin"]))
    h = np.maximum(np.bincount(lu, b["link_weight"] * f[b["link_feature"]], units), 0)
    out = np.zeros((b["vertices"], 3))
    np.add.at(out, b["entry_vertex"], b["entry_offset"] * np.repeat(h, np.diff(b["entry_begin"]))[:, None])
    return out, h
