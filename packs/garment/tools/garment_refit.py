"""pack:garment — refits existing garments when the body measurements change (offline authoring / baking).

The garment is not stretched: its sewing pattern is drafted again for the new body, so ease, lengths and
seams stay those of the design. Input is schemas/yun.body_measurements.schema.json plus the character GLB
it belongs to. When the GLB already has that body, its own mesh gives every detail measurement; when it
does not, the measurements the schema lacks follow the ones it has (rescale()).

  garment_refit.py --character body.glb --write-measurements body.json           measure a mesh
  garment_refit.py --character body.glb --measurements body.json --garment a.garment.json b.garment.json --out-dir out
  ... --check    exit 3 when an output is out of date, writes nothing (for a bake script)
  ... --watch    keeps running and refits whenever an input file changes
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys
import time
from concurrent.futures import ProcessPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import garment_gen  # noqa: E402
from body_measure import SHARED, shared_measurements  # noqa: E402

# A pattern outside these bounds is a wrong unit or a broken body, not a person (metres).
RANGE = {"height": (0.5, 2.6), "shoulder_width": (0.12, 0.7), "chest": (0.35, 2.2), "waist": (0.3, 2.2), "hip": (0.35, 2.4),
         "arm_length": (0.15, 0.95), "inseam": (0.18, 1.35), "neck": (0.15, 0.8)}
VERTICAL = ("armscye_depth", "bust_line", "vert_bust_line", "waist_line", "hips_line", "crotch_hip_diff")


def load_measurements(path):
    with open(path, encoding="utf-8") as f:
        m = json.load(f)
    if not isinstance(m, dict) or m.get("version") != 1 or m.get("units") != "m":
        raise ValueError(f"{path}: expected version 1 in metres (schemas/yun.body_measurements.schema.json)")
    extra = set(m) - set(SHARED) - {"version", "units", "$schema"}
    if extra:
        raise ValueError(f"{path}: unknown keys {sorted(extra)}")
    for k in SHARED:
        v = m.get(k)
        if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
            raise ValueError(f"{path}: {k} must be a number")
        if not RANGE[k][0] <= v <= RANGE[k][1]:
            raise ValueError(f"{path}: {k} = {v} m is outside {RANGE[k]}")
    if m["inseam"] >= 0.65 * m["height"]:
        raise ValueError(f"{path}: inseam {m['inseam']} m does not fit height {m['height']} m")
    return {k: float(m[k]) for k in SHARED}


def rescale(body, extra, joints, have, want):
    """GarmentCode body (cm), placement heights and joints of `have` -> the same person measuring `want` (m).

    Equal measurements return the input unchanged."""
    r = {k: want[k] / have[k] for k in SHARED}
    if all(abs(x - 1) < 1e-4 for x in r.values()):
        return dict(body), dict(extra), dict(joints)
    torso = (want["height"] - want["inseam"]) / (have["height"] - have["inseam"])
    b, limb = dict(body), 1 + 0.5 * (r["chest"] - 1)  # arms and calves gain about half of what the trunk does
    ease = body["waist"] - have["waist"] * 100  # clearance measure() adds to every girth
    girth = lambda k, s: (body[k] - ease) * s + ease
    b["height"] = want["height"] * 100
    b["head_l"] = body["head_l"] * torso
    b["neck_w"] = body["neck_w"] * r["neck"]
    b["shoulder_w"] = body["shoulder_w"] * r["shoulder_width"]
    b["arm_length"] = body["arm_length"] * r["arm_length"]
    drop = math.tan(math.radians(body["shoulder_incl"])) * (body["shoulder_w"] - body["neck_w"])
    b["shoulder_incl"] = min(max(math.degrees(math.atan2(drop * torso, max(b["shoulder_w"] - b["neck_w"], 1.0))), 5), 35)
    for k in VERTICAL:
        b[k] = body[k] * torso
    b["waist_over_bust_line"] = b["waist_line"] + (body["waist_over_bust_line"] - body["waist_line"]) * r["chest"]
    b["bust_line"] = b["vert_bust_line"] + (body["bust_line"] - body["vert_bust_line"]) * r["chest"]
    for k, s in (("bust", r["chest"]), ("underbust", r["chest"]), ("waist", r["waist"]), ("hips", r["hip"]),
                 ("leg_circ", r["hip"]), ("wrist", 1 + 0.5 * (limb - 1))):
        b[k] = girth(k, s)
    for back, whole in (("back_width", "bust"), ("waist_back_width", "waist"), ("hip_back_width", "hips")):
        b[back] = body[back] * b[whole] / body[whole]
    b["bust_points"], b["bum_points"] = body["bust_points"] * r["chest"], body["bum_points"] * r["hip"]
    side = math.tan(math.radians(body["hip_inclination"])) * body["hips_line"]
    side += ((b["hips"] - body["hips"]) - (b["waist"] - body["waist"])) / (2 * math.pi)
    b["hip_inclination"] = min(max(math.degrees(math.atan2(side, b["hips_line"])), 3), 25)
    crotch0, crotch = extra["crotch_height"], extra["crotch_height"] * r["inseam"]
    height = lambda y: y * r["inseam"] if y < crotch0 else crotch + (y - crotch0) * torso
    e = {**extra, "crotch_height": crotch, "waist_height": height(extra["waist_height"]),
         "bicep": (extra["bicep"] - ease) * limb + ease}
    for k in ("knee_circ", "calf_circ"):
        e[k] = (extra[k] - ease) * (1 + 0.5 * (r["hip"] - 1)) + ease
    j = {}
    for n, p in joints.items():
        y = height(p[1] * 100) / 100
        wide = 1 + 0.5 * (r["hip"] - 1) if p[1] * 100 < extra["waist_height"] else r["shoulder_width"]
        j[n] = type(p)([p[0] * wide, y, p[2]]) if isinstance(p, (list, tuple)) else p * [wide, y / p[1] if p[1] else 1.0, 1.0]
    return b, e, j


def digest(*parts):
    h = hashlib.sha256()
    for p in parts:
        h.update(hashlib.sha256(p if isinstance(p, bytes) else p.encode()).digest())
    return h.hexdigest()


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def tool_text():
    here = os.path.dirname(os.path.abspath(__file__))
    return b"".join(read_bytes(os.path.join(here, n)) for n in ("garment_refit.py", "garment_gen.py", "garment_grade.py", "garment_cage.py", "quad_mesh.py", "body_measure.py"))


def draft(job):
    src, measured, cage, design, overrides, edge, material, grade, refit_info, out = job
    mesh, spec = garment_gen.build_garment(src, *measured, design, overrides, edge, material, grade)
    if cage:
        import garment_cage
        path, base, offset = cage
        base_measured = garment_gen.measured_joints(base)
        base_mesh, _ = garment_gen.build_garment(src, *base_measured, design, overrides, edge, material)
        garment_cage.transfer(mesh, base_mesh, base, base_measured[:2], path, measured[:2], offset)
    mesh["refit"] = refit_info
    garment_gen.write_garment(out, mesh, spec)


def refit(a):
    """Refits every garment that is out of date. Returns the outputs that were (or, with --check, are) stale."""
    want = load_measurements(a.measurements)
    glb = read_bytes(a.character)
    stale, jobs = [], []
    if not 2.0 <= a.offset_mm <= 5.0:
        raise ValueError("--offset-mm must be 2 .. 5")
    cage_key = [digest(read_bytes(a.base_character)), a.offset_mm] if a.base_character else []
    for path in a.garment:
        with open(path, encoding="utf-8") as f:
            source = json.load(f)
        design = source.get("name")
        if design not in garment_gen.PRESETS:
            raise ValueError(f"{path}: design '{design}' has no pattern program; only garment_gen.py designs can be refitted")
        kept = source.get("refit", {})
        overrides = {**kept.get("overrides", {}), **garment_gen.parse_overrides(a.set)}
        edge = a.edge_cm or kept.get("edge_cm", 2.5)
        material = a.material if a.material is not None else source.get("material", "")
        grade = a.grade or kept.get("grade", False)
        out = os.path.join(a.out_dir, os.path.basename(path)) if a.out_dir else path
        key = digest(glb, tool_text(), json.dumps([want, design, overrides, edge, material] + (["grade"] if grade else []) + cage_key, sort_keys=True))
        if os.path.isfile(out):
            with open(out, encoding="utf-8") as f:
                if json.load(f).get("refit", {}).get("key") == key:
                    continue
        stale.append(out)
        if a.check:
            continue
        info = {"key": key, "measurements": want, "overrides": overrides, "edge_cm": edge, **({"grade": True} if grade else {})}
        jobs.append((design, overrides, edge, material, grade, info, out))
    if jobs:
        body, extra, joints = garment_gen.measured_joints(a.character)
        have = shared_measurements(a.character, body, extra)
        measured = rescale(body, extra, joints, have, want)
        if a.base_character and any(abs(want[k] / have[k] - 1) > 0.02 for k in SHARED):
            raise ValueError("--base-character needs a --character that already has the measured body")
        cage = (a.character, a.base_character, a.offset_mm / 1000) if a.base_character else None
        jobs = [(a.src or garment_gen.default_src(), measured, cage, *j) for j in jobs]
        if len(jobs) == 1:
            draft(jobs[0])
        else:  # one process per garment: drafting is single threaded
            with ProcessPoolExecutor(min(len(jobs), 4)) as pool:
                list(pool.map(draft, jobs))
    return stale


def stamps(a):
    return [(p, os.stat(p).st_mtime_ns, os.stat(p).st_size) for p in (a.measurements, a.character) if os.path.isfile(p)]


def main(argv=None):
    ap = argparse.ArgumentParser(description="pack:garment refit (offline)")
    ap.add_argument("--character", required=True, help="character .glb the measurements belong to (or the base body)")
    ap.add_argument("--measurements", help="yun.body_measurements JSON")
    ap.add_argument("--write-measurements", metavar="JSON", help="measure --character, write the JSON and stop")
    ap.add_argument("--garment", nargs="+", default=[], help="garments made by garment_gen.py")
    ap.add_argument("--out-dir", help="default: refit in place")
    ap.add_argument("--material", default=None, help="replace the material path (default: keep)")
    ap.add_argument("--set", action="append", default=[], metavar="path=value", help="design parameter override (kept for later refits)")
    ap.add_argument("--edge-cm", type=float, default=0.0)
    ap.add_argument("--grade", action="store_true", help="ease by section and strain limits for heavy bodies (kept for later refits)")
    ap.add_argument("--base-character", help="body the design was made on: start from its sewn shape carried over by a cage (garment_cage.py)")
    ap.add_argument("--offset-mm", type=float, default=3.0, help="smallest distance to the skin after the cage, 2 .. 5")
    ap.add_argument("--src", default=None)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--watch", action="store_true")
    ap.add_argument("--poll-s", type=float, default=0.5)
    a = ap.parse_args(argv)
    if a.write_measurements:
        with open(a.write_measurements, "w", encoding="utf-8", newline="\n") as f:
            json.dump(shared_measurements(a.character), f, indent=2)
            f.write("\n")
        return 0
    if not a.measurements or not a.garment:
        ap.error("--measurements and --garment are required")
    seen = None
    while True:
        now = stamps(a)
        if now != seen:
            seen = now
            try:
                t0 = time.perf_counter()
                stale = refit(a)
                print(f"{'out of date' if a.check else 'refitted'}: {len(stale)} of {len(a.garment)} ({time.perf_counter() - t0:.2f} s)", flush=True)
                if a.check:
                    return 3 if stale else 0
            except (OSError, ValueError, KeyError) as e:  # a watcher outlives a half-written or wrong file
                print(f"refit failed, garments kept: {e}", file=sys.stderr, flush=True)
                if not a.watch:
                    return 1
        if not a.watch:
            return 0
        time.sleep(a.poll_s)


if __name__ == "__main__":
    sys.exit(main())
