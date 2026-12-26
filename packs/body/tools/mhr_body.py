"""Parametric MHR body -> Character Conditioner source (Phase J-2, pack:body). NumPy only, offline.

  yunreal setup --packs body
  python -P packs/body/tools/mhr_body.py make --out work/tall --preset tall_slim
  python -P packs/body/tools/mhr_body.py make --out work/me --height 1.72 --build 0.4 --legs 1.03 --waist 0.82
  python -P packs/body/tools/mhr_body.py make --out work/x --measurements x.body_measurements.json

Writes <out>.source.json (for the `character.condition` MCP tool) and <out>.body_measurements.json
(schemas/yun.body_measurements.schema.json, measured on the solved body, not copied from the request).
The outputs derive from the MHR model data (Apache-2.0, Meta): keep the license and the notice in
THIRD_PARTY_LICENSES.md with any copy you ship.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from body_measure import KEYS, Tape  # noqa: E402
import mhr_correctives  # noqa: E402
import mhr_uv  # noqa: E402
from mhr_rig import LODS, NUM_BODY_IDENTITY, NUM_IDENTITY, MhrRig, default_model_dir  # noqa: E402

UPSTREAM = "https://github.com/facebookresearch/MHR/tree/v1.2.2"
SCALES = ("scale_spine_length", "scale_neck_length", "scale_shoulder_width", "scale_uparms", "scale_lowarms",
          "scale_hip_width", "scale_uplegs", "scale_lowlegs")
IDENTITY_LIMIT = 3.0
# Girth change per unit of --build (-1 = slim, 0 = average, 1 = heavy).
BUILD = {"chest": 0.14, "waist": 0.24, "hip": 0.13, "neck": 0.03}

PRESETS = {
    "average": {},
    "tall_slim": {"height": 1.90, "build": -0.8, "legs": 1.02},
    "short_heavy": {"height": 1.58, "build": 0.9},
    "athletic": {"height": 1.82, "shoulders": 1.03, "chest": 1.08, "waist": 0.85, "hip": 1.03},
    "curvy": {"height": 1.66, "chest": 0.98, "waist": 0.74, "hip": 1.08},
}

# Engine joint <- MHR joint that places it. The other MHR joints (twist, tarsal, finger tip, tongue, ...)
# give their weight to the nearest mapped ancestor; the conditioner adds its own twist joints.
JOINTS = [("Root", None, None), ("pelvis", "Root", "root"), ("spine_01", "pelvis", "c_spine1"), ("spine_02", "spine_01", "c_spine2"),
          ("spine_03", "spine_02", "c_spine3"), ("neck_01", "spine_03", "c_neck"), ("head", "neck_01", "c_head"),
          ("jaw", "head", "c_jaw"), ("eye_l", "head", "l_eye"), ("eye_r", "head", "r_eye")]
for _s in ("l", "r"):
    JOINTS += [(f"clavicle_{_s}", "spine_03", f"{_s}_clavicle"), (f"upperarm_{_s}", f"clavicle_{_s}", f"{_s}_uparm"),
               (f"lowerarm_{_s}", f"upperarm_{_s}", f"{_s}_lowarm"), (f"hand_{_s}", f"lowerarm_{_s}", f"{_s}_wrist")]
    for _f in ("thumb", "index", "middle", "ring", "pinky"):
        JOINTS += [(f"{_f}_0{k}_{_s}", f"hand_{_s}" if k == 1 else f"{_f}_0{k - 1}_{_s}", f"{_s}_{_f}{k}") for k in (1, 2, 3)]
    JOINTS += [(f"thigh_{_s}", "pelvis", f"{_s}_upleg"), (f"calf_{_s}", f"thigh_{_s}", f"{_s}_lowleg"),
               (f"foot_{_s}", f"calf_{_s}", f"{_s}_foot"), (f"ball_{_s}", f"foot_{_s}", f"{_s}_ball")]
# Bone ends that are not the first mapped child.
TAILS = {"head": "c_head_null", "eye_l": "l_eye_null", "eye_r": "r_eye_null", "jaw": "c_jaw_null", "hand_l": "l_middle1", "hand_r": "r_middle1",
         "spine_03": "c_neck", "pelvis": "c_spine1", **{f"{f}_03_{s}": f"{s}_{f}_null" for s in "lr" for f in ("thumb", "index", "middle", "ring", "pinky")}}


def targets(neutral: dict, options: dict) -> dict:
    """All eight measurements: the average body scaled to the height, then build, proportions and explicit values."""
    height = options.get("height", neutral["height"])
    # Bone scales change lengths, not the head and neck, so the neck keeps its average girth.
    out = {k: v * (1.0 if k == "neck" else height / neutral["height"]) for k, v in neutral.items()}
    build = options.get("build", 0.0)
    for k, g in BUILD.items():
        out[k] *= 1.0 + g * build
    for flag, key in (("legs", "inseam"), ("arms", "arm_length"), ("shoulders", "shoulder_width")):
        out[key] *= options.get(flag, 1.0)
    out.update({k: options[k] for k in KEYS if k in options})
    return out


def solve(rig: MhrRig, tape: Tape, want: dict, iterations: int = 12):
    """Damped Gauss-Newton on bone scales and body shape; a weak prior keeps the body near the average."""
    bounds = np.array([max(abs(b) for b in rig.limits[n]) for n in SCALES] + [IDENTITY_LIMIT] * NUM_BODY_IDENTITY)
    n = len(bounds)

    def shape(z):
        x = z * bounds
        return np.pad(x[len(SCALES):], (0, NUM_IDENTITY - NUM_BODY_IDENTITY)), dict(zip(SCALES, x))

    def residual(z):
        got = tape.measure(*rig.body(*shape(z)))
        return np.concatenate([[(got[k] - want[k]) * 100.0 for k in KEYS], 0.15 * z])  # cm; the prior is a fraction of the limit

    z = np.zeros(n)
    r = residual(z)
    damping = 1e-3
    for _ in range(iterations):
        eps = 1e-2
        jac = np.stack([(residual(z + eps * e) - r) / eps for e in np.eye(n)], 1)
        improved = False
        for _ in range(6):
            step = np.linalg.solve(jac.T @ jac + damping * np.eye(n), -jac.T @ r)
            trial = np.clip(z + step, -1.0, 1.0)
            rt = residual(trial)
            if rt @ rt < r @ r - 1e-6:
                improved = r @ r - rt @ rt > 1e-4
                z, r, damping = trial, rt, max(damping * 0.3, 1e-6)
                break
            damping *= 8.0
        if not improved:
            break
    return shape(z), z


def convert(rig: MhrRig, vertices, joints):
    """Engine joints (cm) and per-vertex influences on them."""
    at = {n: i for i, n in enumerate(rig.joint_names)}
    index = {name: i for i, (name, _, _) in enumerate(JOINTS)}
    by_mhr = {mhr: index[name] for name, _, mhr in JOINTS if mhr}
    remap = np.zeros(len(rig.joint_names), int)
    for i, n in enumerate(rig.joint_names):
        j = i
        while j >= 0 and rig.joint_names[j] not in by_mhr:
            j = rig.parents[j]
        remap[i] = by_mhr[rig.joint_names[j]] if j >= 0 else index["pelvis"]
    out = []
    for name, parent, mhr in JOINTS:
        head = joints[at[mhr]] if mhr else np.array([joints[at["root"]][0], vertices[:, 1].min(), joints[at["root"]][2]])
        child = TAILS.get(name) or next((m for _, p, m in JOINTS if p == name and m), None)
        tail = joints[at[child]] if child else head + (np.array([0.0, 0.0, 7.0]) if name.startswith("ball") else np.array([0.0, 10.0, 0.0]))
        out.append({"name": name, "parent": index[parent] if parent else -1,
                    "head": [round(float(x), 5) for x in head], "tail": [round(float(x), 5) for x in tail]})
    influences = []
    for idx, w in zip(remap[rig.skin_indices], rig.skin_weights):
        acc: dict[int, float] = {}
        for j, x in zip(idx.tolist(), w.tolist()):
            if x > 0.0:
                acc[j] = acc.get(j, 0.0) + x
        influences.append([[j, round(x, 6)] for j, x in sorted(acc.items(), key=lambda p: -p[1])])
    return out, influences


def reference_shapes(folder: str, rig: MhrRig, lod: int):
    """Corrective shapes of LOD 1, carried to this LOD's vertices by barycentric coordinates."""
    shapes = mhr_correctives.load_shapes(folder, mhr_correctives.REFERENCE_LOD)
    if lod == mhr_correctives.REFERENCE_LOD:
        return shapes
    ref = MhrRig.load(folder, mhr_correctives.REFERENCE_LOD)
    face, bary, _ = mhr_correctives.closest_points(rig.base_shape, ref.base_shape, ref.faces)
    return mhr_correctives.transfer(shapes, face, bary, ref.faces, len(rig.base_shape))


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def check_measurements(doc: dict) -> dict:
    if doc.get("version") != 1 or doc.get("units") != "m":
        raise SystemExit("measurements: version 1 and units \"m\" are required")
    for k in KEYS:
        v = doc.get(k)
        if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) or v <= 0:
            raise SystemExit(f"measurements: {k} must be a positive number")
    return {k: float(doc[k]) for k in KEYS}


def make(args) -> int:
    options = dict(PRESETS[args.preset])
    if args.measurements:
        with open(args.measurements, encoding="utf-8") as f:
            options = check_measurements(json.load(f))
    options.update({k: getattr(args, k) for k in (*KEYS, "build", "legs", "arms", "shoulders") if getattr(args, k) is not None})
    for k, v in options.items():
        if not math.isfinite(v) or (k != "build" and v <= 0) or (k == "build" and abs(v) > 2):
            raise SystemExit(f"--{k}: value out of range")
    folder = args.models or default_model_dir()
    rig = MhrRig.load(folder, args.lod)
    tape = Tape(rig)
    want = targets(tape.measure(*rig.body()), options)
    (identity, scales), z = solve(rig, tape, want)
    vertices, joints = rig.body(identity, scales)
    got = tape.measure(vertices, joints)
    error = {k: round((got[k] - want[k]) * 100.0, 2) for k in KEYS}
    worst = max(abs(e) for e in error.values())
    names = [*SCALES, *(f"identity_{i}" for i in range(NUM_BODY_IDENTITY))]
    measurements = {"version": 1, "units": "m", **{k: round(got[k], 4) for k in KEYS}}
    joint_docs, influences = convert(rig, vertices, joints)
    name = args.name or os.path.basename(args.out)
    archives = ("mhr-assets-v1-common.zip", f"mhr-assets-v1-lod{args.lod}.zip")
    doc = {
        "name": name, "unit_scale": 0.01, "up": "y", "forward": "+z",
        "license": {"spdx": "Apache-2.0", "author": "Meta Platforms, Inc. and affiliates (Momentum Human Rig)",
                    "source_url": UPSTREAM, "title": f"MHR v1.2.2 body model, LOD {args.lod}"},
        "modifications": "MHR v1.2.2 body shaped to the given measurements, 127 joints merged into the engine humanoid, pose correctives and face expressions left out",
        "body_measurements": measurements,
        "files": [{"path": a, "sha256": sha256(os.path.join(folder, a))} for a in archives],
        "positions": np.round(vertices, 5).tolist(), "triangles": rig.faces.tolist(), "joints": joint_docs, "influences": influences,
    }
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    if args.uv:  # glTF: v down
        uv, uv_triangles, _ = mhr_uv.layout(folder, args.lod)
        doc["uvs"] = np.round(np.stack([uv[:, 0], 1.0 - uv[:, 1]], 1), 6).tolist()
        doc["uv_triangles"] = uv_triangles.tolist()
    if args.correctives:
        shapes = reference_shapes(folder, rig, args.lod)
        baked = mhr_correctives.bake(rig, JOINTS, scales, mhr_correctives.load_network(folder), shapes)
        doc["pose_correctives"] = os.path.basename(args.out) + ".correctives.bin"
        doc["modifications"] = doc["modifications"].replace("pose correctives and", "pose correctives baked for the engine joints,")
        mhr_correctives.write(args.out + ".correctives.bin", baked)
    with open(args.out + ".source.json", "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, separators=(",", ":"))
    with open(args.out + ".body_measurements.json", "w", encoding="utf-8", newline="\n") as f:
        json.dump(measurements, f, indent=2)
        f.write("\n")
    print(json.dumps({"name": name, "vertices": len(vertices), "triangles": len(rig.faces), "measurements": measurements,
                      "error_cm": error, "at_limit": [n for n, x in zip(names, z) if abs(x) > 0.999]}))
    if worst > args.tolerance_cm:
        print(f"warning: the model could not reach the request (worst {worst} cm, tolerance {args.tolerance_cm} cm)", file=sys.stderr)
        return 3
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    m = sub.add_parser("make", help="solve a body and write the conditioner source")
    m.add_argument("--out", required=True, help="output path without extension")
    m.add_argument("--name", default="")
    m.add_argument("--preset", choices=sorted(PRESETS), default="average")
    m.add_argument("--measurements", default="", help="yun.body_measurements JSON to match (replaces --preset)")
    m.add_argument("--build", type=float, help="-1 slim .. 0 average .. 1 heavy")
    for k, text in (("legs", "inseam"), ("arms", "arm length"), ("shoulders", "shoulder width")):
        m.add_argument(f"--{k}", type=float, help=f"{text} relative to the average proportion (1 = average)")
    for k in KEYS:
        m.add_argument(f"--{k.replace('_', '-')}", type=float, help="metres")
    m.add_argument("--lod", type=int, choices=LODS, default=1)
    m.add_argument("--uv", action="store_true", help="add the shared UV layout (one atlas for every body and LOD)")
    m.add_argument("--correctives", action="store_true", help="also write <out>.correctives.bin (pose-dependent shapes)")
    m.add_argument("--models", default="", help="folder with the release zips (default: the model cache)")
    m.add_argument("--tolerance-cm", type=float, default=1.0)
    m.set_defaults(func=make)
    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
