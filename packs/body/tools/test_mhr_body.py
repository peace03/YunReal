"""python -P packs/body/tools/test_mhr_body.py   The solver part needs the pack (yunreal setup --packs body); it says so when skipped."""
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mhr_body as mb  # noqa: E402
from body_measure import KEYS, Tape, hull_perimeter  # noqa: E402
import mhr_correctives as mc  # noqa: E402
import mhr_uv as mu  # noqa: E402
from mhr_rig import MhrRig, default_model_dir, euler_xyz_quat, quat_mul, quat_rotate  # noqa: E402


def close(a, b, eps):
    assert np.max(np.abs(np.asarray(a, float) - np.asarray(b, float))) <= eps, (a, b)


a = np.linspace(0, 2 * math.pi, 720, endpoint=False)
close(hull_perimeter(np.stack([np.cos(a), np.sin(a)], 1)), 2 * math.pi, 1e-3)
square = [[0, 0], [1, 0], [1, 1], [0, 1], [0.5, 0.2], [0.5, 0.0]]
close(hull_perimeter(np.array(square, float)), 4.0, 1e-9)
qz = euler_xyz_quat(np.array([0.0, 0.0, math.pi / 2]))
close(quat_rotate(qz, np.array([1.0, 0, 0])), [0, 1, 0], 1e-9)
close(quat_rotate(quat_mul(qz, qz), np.array([1.0, 0, 0])), [-1, 0, 0], 1e-9)

neutral = dict(zip(KEYS, (1.7, 0.35, 1.0, 0.9, 1.05, 0.5, 0.8, 0.38)))
assert mb.targets(neutral, {}) == neutral
t = mb.targets(neutral, {"height": 1.87, "build": 1.0, "legs": 1.05, "hip": 1.2})
close([t["height"], t["waist"], t["inseam"], t["hip"]], [1.87, 0.9 * 1.1 * 1.24, 0.8 * 1.1 * 1.05, 1.2], 1e-9)
good = {"version": 1, "units": "m", **neutral}
assert mb.check_measurements(good) == neutral
for bad in ({"units": "cm"}, {"version": 2}, {"hip": -1}, {"hip": "1"}, {"neck": float("nan")}, {"chest": True}):
    try:
        mb.check_measurements({**good, **bad})
    except SystemExit:
        continue
    raise AssertionError(bad)

schema = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "schemas", "yun.body_measurements.schema.json"), encoding="utf-8"))
assert set(schema["required"]) == {"version", "units", *KEYS}

# Closest points: inside a triangle, past an edge, past a corner; labels restrict the faces.
tri_v, tri_f = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 5.0], [1, 0, 5], [0, 1, 5]], float), np.array([[0, 1, 2], [3, 4, 5]])
f, b, d = mc.closest_points(np.array([[0.2, 0.3, 1.0], [0.5, -2, 0], [-1, -1, 0]]), tri_v, tri_f)
assert f.tolist() == [0, 0, 0]
close(b, [[0.5, 0.2, 0.3], [0.5, 0.5, 0], [1, 0, 0]], 1e-9)
close(d, [1, 2, math.sqrt(2)], 1e-9)
assert mc.closest_points(np.array([[0.2, 0.3, 1.0]]), tri_v, tri_f, (np.array([7]), np.array([3, 7])))[0].tolist() == [1]
# Sparse transfer = dense transfer.
unit, vertex, offset = np.array([0, 0, 1]), np.array([0, 2, 1]), np.array([[1.0, 0, 0], [0, 1, 0], [0, 0, 2]])
u, v, o, size = mc.transfer((unit, vertex, offset, (2, 3)), np.array([0, 0]), np.array([[0.5, 0.25, 0.25], [0, 1, 0]]), tri_f[:1], 2)
dense = np.zeros((2, 2, 3))
dense[u, v] = o
close(dense, [[[0.5, 0.25, 0], [0, 0, 0]], [[0, 0, 0.5], [0, 0, 2]]], 1e-12)
# UV coverage and packing on two overlapping squares.
quads = np.array([[0, 0], [1, 0], [1, 1], [0, 1], [0.5, 0.5], [1.0, 0.5], [1.0, 1.0], [0.5, 1.0]])
quad_f = np.array([[0, 1, 2], [0, 2, 3], [4, 5, 6], [4, 6, 7]])
assert (mu.coverage(quads, quad_f, 64) > 1).sum() > 900
packed = mu.pack(quads, quad_f, 256)
assert (mu.coverage(packed, quad_f, 512) > 1).sum() == 0 and packed.min() >= 0 and packed.max() <= 1
flat = mu.distortion(np.pad(quads, ((0, 0), (0, 1))), quad_f, packed, quad_f)
close([flat["anisotropy_p95"], flat["scale_p5"]], [1, 1], 1e-3)

if os.path.isfile(os.path.join(default_model_dir(), "mhr-assets-v1-lod3.zip")):
    rig = MhrRig.load(lod=3)
    v, joints = rig.body()
    close(v, rig.base_shape, 1e-3)  # bind pose reproduces the base shape
    tape = Tape(rig)
    want = mb.targets(tape.measure(v, joints), mb.PRESETS["tall_slim"])
    (identity, scales), z = mb.solve(rig, tape, want)
    v, joints = rig.body(identity, scales)
    got = tape.measure(v, joints)
    close([got[k] for k in KEYS], [want[k] for k in KEYS], 0.005)
    assert np.abs(z).max() < 1.0
    docs, influences = mb.convert(rig, v, joints)
    assert all(d["parent"] < i for i, d in enumerate(docs)) and len(docs) == len(mb.JOINTS)
    close([sum(w for _, w in i) for i in influences], np.ones(len(influences)), 1e-4)

    # Correctives from engine joint rotations against the whole MHR network (LOD 3 shapes, cached after the first run).
    network, shapes = mc.load_network(default_model_dir()), mc.load_shapes(default_model_dir(), 3)
    baked = mc.bake(rig, mb.JOINTS, {}, network, shapes)
    at = {n: i for i, n in enumerate(rig.joint_names)}
    bind = rig.skin_matrices({})[3]
    for params, limit in (({}, 1e-9), ({"l_elbow_bend": 1.5, "r_elbow_bend": 1.0}, 0.2), ({"l_uparm_rz": 1.0, "l_uparm_ry": 0.5, "l_uparm_twist": 0.8}, 0.1),
                          ({"r_lowarm_twist": -1.2, "r_wrist_rz": 0.6, "r_wrist_ry": 0.3}, 0.1), ({"l_upleg_rz": -1.2, "l_upleg_twist": 0.5, "l_knee_bend": 1.5}, 0.4)):
        q = rig.skin_matrices(params)[3]
        turns = np.array([quat_mul(q[at[m]], bind[at[m]] * [-1, -1, -1, 1]) if m else [0, 0, 0, 1.0] for _, _, m in mb.JOINTS])
        want = mc.full_offsets(rig, network, shapes, params)
        got = mc.evaluate(baked, turns)[0]
        assert np.linalg.norm(got - want, axis=1).max() <= limit, params
        assert not params or np.linalg.norm(want, axis=1).max() > 0.5
    print("OK (with model data)")
else:
    print("OK (solver part SKIPPED: pack:body is not installed)")
