"""python -P packs/body/tools/test_mhr_body.py   The solver part needs the pack (yunreal setup --packs body); it says so when skipped."""
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mhr_body as mb  # noqa: E402
from body_measure import KEYS, Tape, hull_perimeter  # noqa: E402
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
    print("OK (with model data)")
else:
    print("OK (solver part SKIPPED: pack:body is not installed)")
