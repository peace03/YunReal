#!/usr/bin/env python3
"""Refine loop (item 215, Phase E5): quality gate -> fix rules -> scene.patch -> gate again.

Rules, one per failing gate category (entity-addressed ops, converted to RFC 6902 on the live world):
  colliders  a solid mesh without a Collider gets a static box: on its parent when the parent owns only
             this mesh at its origin (restores the usual parent body + child mesh layout), else on itself.
             Box half extents are the world size / 2 (primitive colliders ignore scale).
  sightline  the reported first_blocker (if it is not a static structural piece) moves sideways, out of the
             view cone: perpendicular offset >= blocker half width + target half width + margin.
  budget     the most expensive optional pass group (DDGI probes, many-lights ReSTIR, volumetric fog, depth of
             field, motion blur, contact shadows) is reduced one step: halve its quality knob when that
             is estimated to cover the overrun, else switch the feature off.
  exposure   PostProcessVolume.exposure_ev moves by log2(target mean / measured mean), clamped to +-2 EV.
Stop rules: at most --max-iter iterations (3), stop when the gate passes or after two iterations in a
row without score gain. A step that lowers a category it did not target is rolled back (scene.rollback)
and its fixes are dropped; so is a step that lowers the total score, and the rule
for that category then takes its stronger option (budget: switch the group off instead of halving).
The accepted fixes are re-checked in a fresh player session.

  python -P scripts/refine_loop.py --config scripts/quality_gates/upsilon_core.json --defect <defect.json> --out <dir>
Exit code: 0 final gate passes, 1 not fixed, 2 could not run. Writes <out>/refine.json.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import math
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("quality_gate", os.path.join(HERE, "quality_gate.py"))
qg = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(qg)

# (group, pass name prefixes, PostProcessVolume enable field, [(field, kind, factor, min, est. saving share)])
BUDGET_GROUPS = [
    ("probe_gi", ("rtl_ddgi", "probe_gi"), "probe_gi_enabled", [("probe_gi_rays", "scale", 0.5, 16, 0.45)]),
    ("many_lights", ("rtl_restir", "rtl_upsample", "many_lights"), "many_lights_enabled", [("many_lights_candidates", "scale", 0.5, 2, 0.35)]),
    ("volumetric_fog", ("PostFx_VolumetricFog", "volumetric_fog", "froxel"), "volumetric_fog_enabled", []),
    ("dof", ("PostFx_DoF", "dof"), "dof_enabled", []),
    ("motion_blur", ("PostFx_MotionBlur", "motion_blur"), "motion_blur_enabled", []),
    ("contact_shadows", ("contact_shadow",), "contact_shadows_enabled", []),
]
TOTAL_TOLERANCE = 0.5  # score points; a step that lowers the total is rolled back
TOLERANCE = {"budget": 0.03, "sightline": 0.01, "colliders": 0.0, "exposure": 0.02, "validation": 0.0}


def ppv_entity(ents):
    for e in ents:
        if "PostProcessVolume" in e.get("components", {}):
            return e
    return None


def fix_budget(cat, ents, cfg, escalate=False):
    ppv = ppv_entity(ents)
    if ppv is None:
        return [], "no PostProcessVolume"
    vol, m, b = ppv["components"]["PostProcessVolume"], cat["metrics"], cfg.get("budget", {})
    over = max([m[k] - b[k] for k in ("gpu_ms", "p50_ms") if k in b and m.get(k) is not None] + [0.0])
    best = None
    for name, prefixes, enable, steps in BUDGET_GROUPS:
        if not vol.get(enable, False):
            continue
        cost = sum(v for k, v in m["passes"].items() if k.startswith(prefixes))
        if best is None or cost > best[1]:
            best = (name, cost, enable, steps)
    if best is None or best[1] <= 0.0:
        return [], "no optional pass group to reduce"
    name, cost, enable, steps = best
    for field, kind, factor, lo, share in steps:
        cur = vol.get(field)
        if escalate or cur is None or cur <= lo or cost * share < over * 1.2:
            continue
        new = max(lo, int(round(cur * factor)) if isinstance(cur, int) else cur * factor)
        return [{"op": "replace", "entity": ppv["id"], "path": f"/components/PostProcessVolume/{field}", "value": new}], \
            f"{name}: {field} {cur} -> {new} (group {cost:.3f} ms, over {over:.3f} ms)"
    return [{"op": "replace", "entity": ppv["id"], "path": f"/components/PostProcessVolume/{enable}", "value": False}], \
        f"{name}: {enable} -> false (group {cost:.3f} ms, over {over:.3f} ms)"


def world_pos(eid, by_id):
    """World position from the parent chain (rotation ignored, like quality_gate.world_boxes)."""
    t = by_id[eid].get("components", {}).get("Transform", {})
    pos = list(t.get("position", [0, 0, 0]))
    parent = by_id[eid].get("parent")
    if parent in by_id:
        ppos = world_pos(parent, by_id)
        pscl = by_id[parent].get("components", {}).get("Transform", {}).get("scale", [1, 1, 1])
        pos = [ppos[k] + pscl[k] * pos[k] for k in range(3)]
    return pos


def half_extents(eid, by_id, boxes):
    col = by_id[eid].get("components", {}).get("Collider")
    if col and col.get("shape", "box") == "box":
        return col.get("half_extents", [0.5, 0.5, 0.5])
    sizes = [b["size"] for cid, b in boxes.items() if cid == eid or by_id[cid].get("parent") == eid]
    if sizes:
        return [max(sz[k] for sz in sizes) / 2 for k in range(3)]
    return [0.5, 0.5, 0.5]


def fix_sightline(cat, ents, cfg, escalate=False):
    boxes, by_id = qg.world_boxes(ents, cfg.get("colliders", {}).get("bounds", {}))
    rcfg = cfg.get("refine", {})
    immovable = set(rcfg.get("immovable_tags", ["greybox", "structure"]))
    ops, notes, moved = [], [], set()
    for f in cat["failures"]:
        b = f.get("first_blocker")
        while b in by_id and by_id[b].get("parent") in by_id:  # move the whole prop (root of the chain)
            b = by_id[b]["parent"]
        if not b or b not in by_id or b in moved:
            notes.append(f"{f['target']}: no movable blocker ({f.get('first_blocker') or 'none'})")
            continue
        if set(by_id[b].get("tags", [])) & immovable or b in (f["from"], f["to"]):
            notes.append(f"{f['target']}: blocker {b} is structural")
            continue
        eye, tgt, c = world_pos(f["from"], by_id), world_pos(f["to"], by_id), world_pos(b, by_id)
        dx, dz = tgt[0] - eye[0], tgt[2] - eye[2]
        ln = math.hypot(dx, dz) or 1.0
        n = (-dz / ln, dx / ln)
        o = (c[0] - eye[0]) * n[0] + (c[2] - eye[2]) * n[1]
        hb, ht = half_extents(b, by_id, boxes), half_extents(f["to"], by_id, boxes)
        need = abs(n[0]) * (hb[0] + ht[0]) + abs(n[1]) * (hb[2] + ht[2]) + rcfg.get("margin_m", 0.25)
        shift = (1.0 if o >= 0 else -1.0) * need - o
        local = by_id[b].get("components", {}).get("Transform", {}).get("position", [0, 0, 0])
        new = [round(local[0] + shift * n[0], 4), local[1], round(local[2] + shift * n[1], 4)]
        ops.append({"op": "replace", "entity": b, "path": "/components/Transform/position", "value": new})
        moved.add(b)
        notes.append(f"{f['target']}: move {b} {local} -> {new} ({shift:+.2f} m across the view)")
    return ops, "; ".join(notes)


def fix_colliders(cat, ents, cfg, escalate=False):
    boxes, by_id = qg.world_boxes(ents, cfg.get("colliders", {}).get("bounds", {}))
    children = {}
    for e in ents:
        if e.get("parent"):
            children.setdefault(e["parent"], []).append(e["id"])
    ops, notes = [], []
    for f in cat["failures"]:
        eid = f["target"]
        size = boxes[eid]["size"]
        host = eid
        parent = by_id[eid].get("parent")
        if parent in by_id and "Collider" not in by_id[parent].get("components", {}):
            meshes = [c for c in children.get(parent, []) if "MeshRenderer" in by_id[c].get("components", {})]
            local = by_id[eid].get("components", {}).get("Transform", {}).get("position", [0, 0, 0])
            pscale = by_id[parent].get("components", {}).get("Transform", {}).get("scale", [1, 1, 1])
            if meshes == [eid] and all(abs(v) < 1e-6 for v in local) and all(abs(v - 1) < 1e-6 for v in pscale):
                host = parent
        half = [round(s / 2, 4) for s in size]
        comps = by_id[host].get("components", {})
        if "RigidBody" not in comps:
            ops.append({"op": "add", "entity": host, "path": "/components/RigidBody", "value": {"motion_type": "static", "mass": 0.0}})
        ops.append({"op": "add", "entity": host, "path": "/components/Collider", "value": {"shape": "box", "half_extents": half}})
        notes.append(f"{eid}: static box collider {half} on {host}")
    return ops, "; ".join(notes)


def fix_exposure(cat, ents, cfg, escalate=False):
    ppv = ppv_entity(ents)
    rows = cat["metrics"].get("captures", [])
    if ppv is None or not rows:
        return [], "no PostProcessVolume / captures"
    mean = sum(r["mean_luma"] for r in rows) / len(rows)
    target = cfg.get("exposure", {}).get("target_mean_luma", 0.25)
    delta = max(-2.0, min(2.0, math.log2(target / max(mean, 1e-3))))
    cur = ppv["components"]["PostProcessVolume"].get("exposure_ev", 0.0)
    return [{"op": "replace", "entity": ppv["id"], "path": "/components/PostProcessVolume/exposure_ev", "value": round(cur + delta, 3)}], \
        f"exposure_ev {cur} -> {cur + delta:.3f}"


RULES = {"colliders": fix_colliders, "sightline": fix_sightline, "budget": fix_budget, "exposure": fix_exposure}


def summary(v):
    return {"score": v["score"], "pass": v["pass"], "categories": {k: {"pass": c["pass"], "score": c["score"]} for k, c in v["categories"].items()},
            "gpu_ms": v["categories"]["budget"]["metrics"].get("gpu_ms"), "p50_ms": v["categories"]["budget"]["metrics"].get("p50_ms"),
            "failures": [{k: f.get(k) for k in ("category", "code", "target", "value", "limit")} for f in v["failures"]]}


def refine(config_path, exe, out_dir, defect, max_iter=3):
    with open(config_path, encoding="utf-8") as f:
        cfg = json.load(f)
    os.makedirs(out_dir, exist_ok=True)
    t0 = time.time()
    s = qg.Session(exe, cfg["scene"], os.path.join(out_dir, "refine_player.log"), cfg.get("width", 1920), cfg.get("height", 1080))
    accepted, steps = [], []
    try:
        qg.apply_ops(s, defect)
        v = qg.evaluate(s, cfg, out_dir, "it0")
        history = [summary(v)]
        no_gain, escalate = 0, set()
        for it in range(1, max_iter + 1):
            if v["pass"]:
                break
            ents = qg.entities(s)
            plan = {}
            for k, c in v["categories"].items():
                if not c["pass"] and k in RULES:
                    ops, note = RULES[k](c, ents, cfg, k in escalate)
                    if ops:
                        plan[k] = (ops, note)
            if not plan:
                steps.append({"iteration": it, "note": "no applicable fix rule"})
                break
            cp = s.call("scene.checkpoint", {"label": f"refine_{it}"})
            for ops, _ in plan.values():
                qg.apply_ops(s, ops)
            nv = qg.evaluate(s, cfg, out_dir, f"it{it}")
            worse = [k for k in nv["categories"] if k not in plan and
                     nv["categories"][k]["score"] < v["categories"][k]["score"] - TOLERANCE.get(k, 0.0)]
            if nv["score"] < v["score"] - TOTAL_TOLERANCE:
                worse.append("total")
            step = {"iteration": it, "fixes": {k: {"ops": o, "note": n} for k, (o, n) in plan.items()},
                    "score_before": v["score"], "score_after": nv["score"], "worsened": worse, "elapsed_s": nv["elapsed_s"]}
            if worse:
                s.call("scene.rollback", {"id": cp["id"]})
                step["rolled_back"] = True
                escalate |= set(plan)  # the gentle step did not help: next time take the stronger one
                steps.append(step)
                history.append(summary(v))
                no_gain += 1
            else:
                accepted += [op for o, _ in plan.values() for op in o]
                steps.append(step)
                no_gain = no_gain + 1 if nv["score"] <= v["score"] + 0.01 else 0
                v = nv
                history.append(summary(v))
            if no_gain >= 2:
                break
    finally:
        s.close()
    # Independent re-check: fresh session, defect + accepted fixes.
    final = qg.run_gate(config_path, exe, out_dir, defect=list(defect) + accepted, tag="final")
    result = {"config": os.path.relpath(config_path, qg.REPO).replace("\\", "/"), "defect": defect,
              "iterations": len(steps), "steps": steps, "history": history, "accepted_fixes": accepted,
              "final": summary(final), "final_detail": final, "fixed": final["pass"], "elapsed_s": round(time.time() - t0, 1)}
    with open(os.path.join(out_dir, "refine.json"), "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1, ensure_ascii=False)
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", required=True)
    ap.add_argument("--defect", help="defect JSON ({'ops': [...]} or a list)")
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--out", default=os.path.join(qg.REPO, "build", "refine_loop"))
    ap.add_argument("--max-iter", type=int, default=3)
    a = ap.parse_args()
    defect = []
    if a.defect:
        with open(a.defect, encoding="utf-8") as f:
            d = json.load(f)
        defect = d.get("ops", []) if isinstance(d, dict) else d
    try:
        r = refine(a.config, a.exe, a.out, defect, a.max_iter)
    except (RuntimeError, OSError, KeyError) as e:
        import traceback
        traceback.print_exc()
        print(json.dumps({"fixed": False, "error": str(e)}))
        return 2
    print(json.dumps({"fixed": r["fixed"], "iterations": r["iterations"], "scores": [h["score"] for h in r["history"]],
                      "final_score": r["final"]["score"], "elapsed_s": r["elapsed_s"]}))
    return 0 if r["fixed"] else 1


if __name__ == "__main__":
    sys.exit(main())
