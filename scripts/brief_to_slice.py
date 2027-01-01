#!/usr/bin/env python3
"""Game brief -> first 3D vertical slice -> quality gate -> refine loop (item 222, Phase F2-b).

  python -P scripts/brief_to_slice.py --brief game-brief.md --out <slice dir in the repo or a game project>
         [--seed-defect] [--max-iter 3] [--gpu-budget-ms 6.0] [--exe <yunreal_player.exe>]
  python -P scripts/brief_to_slice.py --self-test

1. plan    scripts/slice_plan.py turns the one-page brief into a greybox slice plan (deterministic).
2. build   one `yunreal_player --mcp` session (no scene): scene.save (empty world) -> scene.load ->
           material.write per material -> scene.patch (all entities, atomic) -> scene.save. The scene
           file is only written by the engine; fp_interact.ts is copied next to it.
3. walk    fresh session: Player autoWalkSec 2.5 s + sim.step -> moved distance, no fall-through.
4. gate    writes <out>/gate.json (sightline per zone view -> objective, captures, budget) and runs
           scripts/quality_gate.py.
5. refine  if the gate fails: scripts/refine_loop.py; accepted fixes are patched into the scene and
           saved (scene.save). --seed-defect also runs the loop on a seeded defect (objective collider
           removed + a crate stack on the last sightline) to show the loop on this slice.
Writes <out>/report.json (seconds per stage, scores). In a game project it also sets the manifest's active_scene;
when the project has design/, fun_tuning.json goes to design/tuning/ and gate.json/report.json to qa/gates/<out name>/. Exit 0 = final gate passes, 1 = not, 2 = could not run.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))


def _load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


sp = _load("slice_plan")
fun = _load("game_fun")
qg = _load("quality_gate")
rf = _load("refine_loop")
REPO = qg.REPO
FP_SCRIPT = os.path.join(REPO, "samples", "upsilon", "scripts", "fp_interact.ts")


class BuildSession(qg.Session):
    """Player MCP session started without a scene (the build writes the first scene file)."""

    def __init__(self, exe, log_path, width=1280, height=720, project=None):
        os.makedirs(os.path.dirname(log_path), exist_ok=True)
        self.log_path = log_path
        self.log = open(log_path, "w", encoding="utf-8", errors="replace")
        cmd = [os.path.abspath(exe), "--mcp", "--width", str(width), "--height", str(height)]
        if project:
            cmd += ["--project", project]
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1, env=qg.vk_env())
        self.i = 0
        self.rpc("initialize", {})


def rel(path):
    return qg.player_path(path)


def out_project(out_dir):
    """None for a folder inside the repository, else the game project that holds it (required)."""
    if not os.path.isabs(rel(out_dir)):
        return None
    root = qg.project_root(out_dir)
    if not root:
        raise RuntimeError("--out must be inside the engine repository or inside a game project "
                           "(a folder with yunreal.project.json): " + os.path.abspath(out_dir))
    return root


def qa_dirs(project, out_dir):
    """(fun tuning folder, gate/report folder). Projects with design/ keep them there, else in out_dir."""
    if project and os.path.isdir(os.path.join(project, "design")):
        name = os.path.basename(os.path.normpath(out_dir))
        return os.path.join(project, "design", "tuning"), os.path.join(project, "qa", "gates", name)
    return out_dir, out_dir


def set_active_scene(project, scene_path):
    """Points the project manifest (PlayGame.bat) at the new scene; other keys are kept."""
    manifest_path = os.path.join(project, "yunreal.project.json")
    with open(manifest_path, encoding="utf-8-sig") as f:
        manifest = json.load(f)
    manifest["active_scene"] = os.path.relpath(os.path.join(REPO, scene_path), project).replace("\\", "/")
    with open(manifest_path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=3)
        f.write("\n")
    os.replace(manifest_path + ".tmp", manifest_path)
    return manifest["active_scene"]


def build_scene(plan, out_dir, exe, log_dir):
    scene_rel = f"{rel(out_dir)}/{plan['name']}.yun.scene.json"
    os.makedirs(os.path.join(out_dir, "scripts"), exist_ok=True)
    shutil.copyfile(FP_SCRIPT, os.path.join(out_dir, "scripts", "fp_interact.ts"))
    s = BuildSession(exe, os.path.join(log_dir, "build_player.log"), project=out_project(out_dir))
    try:
        s.call("scene.save", {"scene_path": scene_rel})
        s.call("scene.load", {"scene_path": scene_rel})
        for path, m in plan["materials"].items():  # material paths resolve against the loaded scene's folder
            s.call("material.write", dict(m, material_path=path, merge=False))
        # the player's startup world is the default arena: drop it, then add the slice (one atomic patch)
        n0 = len(qg.entities(s))
        ops = [{"op": "remove", "path": f"/entities/{i}"} for i in range(n0 - 1, -1, -1)]
        s.call("scene.patch", {"patch": ops + [{"op": "add", "path": "/entities/-", "value": e} for e in plan["entities"]]})
        s.call("scene.save", {"scene_path": scene_rel})
        errs = s.validation_errors()
    finally:
        s.close()
    return scene_rel, errs


def walk_check(scene_rel, exe, log_dir, seconds=2.5):
    s = qg.Session(exe, scene_rel, os.path.join(log_dir, "walk_player.log"), 1280, 720)
    try:
        ents = qg.entities(s)
        i = qg.index_of(ents)["Player"]
        start = ents[i]["components"]["Transform"]["position"]
        s.call("scene.patch", {"patch": [{"op": "replace", "path": f"/entities/{i}/components/ScriptComponent/props_json",
                                          "value": json.dumps({"autoWalkSec": seconds})}]})
        s.call("sim.step", {"steps": int(seconds * 60) + 60})
        end = qg.entities(s)[i]["components"]["Transform"]["position"]
        errs = s.validation_errors()
    finally:
        s.close()
    moved = math.dist(start, end)
    return {"start": start, "end": [round(v, 3) for v in end], "moved_m": round(moved, 3),
            "fell": end[1] < start[1] - 1.0, "pass": moved > 1.0 and end[1] > start[1] - 1.0, "validation_errors": errs}


def gate_config(plan, scene_rel, gpu_budget_ms):
    n = len(plan["views"])
    return {"scene": scene_rel, "width": 1920, "height": 1080, "camera": plan["views"][0],
            "profile": {"frames": 120, "warmup_frames": 120, "samples": 7},
            "budget": {"gpu_ms": gpu_budget_ms, "p50_ms": 15.0},
            "sightlines": [{"label": f"z{i}_{plan['zones'][i]['objective']}", "from": plan["views"][i], "target": plan["objectives"][i],
                            "look_at": True, "min_visible": 0.5} for i in range(n)],
            "colliders": {"min_extent_m": 0.3, "min_thickness_m": 0.1, "exempt_tags": ["decor", "no_collider", "vfx"]},
            "captures": [{"camera": plan["views"][0], "frames": 48}, {"camera": plan["views"][-1], "frames": 48}],
            "exposure": {"max_black_frac": plan["mood"]["max_black"], "max_white_frac": 0.02,
                         "target_mean_luma": plan["mood"]["target_luma"]},
            "refine": {"immovable_tags": ["greybox", "structure"], "margin_m": 0.25}}


def seeded_defect(plan):
    """Remove the collider of a static objective and drop a crate stack on the last zone's sightline."""
    ents = {e["id"]: e for e in plan["entities"]}
    static = [t for t in plan["objectives"] if ents[t]["components"]["RigidBody"]["motion_type"] == "static"]
    ops = []
    if static:
        ops += [{"op": "remove", "entity": static[0], "path": "/components/Collider"},
                {"op": "remove", "entity": static[0], "path": "/components/RigidBody"}]
    cam = ents[plan["views"][-1]]["components"]["Transform"]["position"]
    tgt = ents[plan["objectives"][-1]]["components"]["Transform"]["position"]
    mid = [cam[k] + 0.55 * (tgt[k] - cam[k]) for k in range(3)]
    ops += [{"op": "add", "path": "/entities/-", "value": {"id": "SeedStack", "tags": ["prop"], "components": {
                "Transform": {"position": [round(mid[0], 3), 0.9, round(mid[2], 3)]}, "RigidBody": {"motion_type": "static", "mass": 0.0},
                "Collider": {"shape": "box", "half_extents": [0.45, 0.9, 0.45]}}}},
            {"op": "add", "path": "/entities/-", "value": {"id": "SeedStackMesh", "parent": "SeedStack", "components": {
                "Transform": {"position": [0, 0, 0], "scale": [0.9, 1.8, 0.9]},
                "MeshRenderer": {"mesh": "procedural://cube", "material": "materials/trim.yun.mat.json", "visible": True}}}}]
    return ops


def save_fixes(scene_rel, ops, exe, log_dir):
    s = qg.Session(exe, scene_rel, os.path.join(log_dir, "save_player.log"), 1280, 720)
    try:
        qg.apply_ops(s, ops)
        s.call("scene.save", {"scene_path": scene_rel})
    finally:
        s.close()


def brief_to_slice(brief_path, out_dir, exe, seed_defect=False, max_iter=3, gpu_budget_ms=6.0):
    t_all = time.perf_counter()
    project = out_project(out_dir)  # refuses other folders before anything is written
    brief = rel(brief_path)
    inside = project and os.path.abspath(brief_path).startswith(project + os.sep)
    if os.path.isabs(brief) and not inside:  # the report must not carry user folders
        brief = os.path.basename(brief_path)
    timings, rep = {}, {"brief": brief}
    log_dir = os.path.join(REPO, "build", "brief_slice", os.path.basename(os.path.normpath(out_dir)))
    shutil.rmtree(log_dir, ignore_errors=True)
    t = time.perf_counter()
    with open(brief_path, encoding="utf-8") as f:
        plan = sp.make_plan(sp.parse_brief(f.read()))
    timings["plan_s"] = round(time.perf_counter() - t, 3)
    rep.update({k: plan[k] for k in ("name", "title", "archetype", "hints", "guessed", "mood", "palette", "zones", "objectives")})
    rep["entity_count"] = len(plan["entities"])
    os.makedirs(out_dir, exist_ok=True)
    tuning_dir, gate_dir = qa_dirs(project, out_dir)
    os.makedirs(gate_dir, exist_ok=True)
    cfg = fun.apply(brief_path, tuning_dir)  # fun mechanics -> brief sections + fun_tuning.json
    rep["fun"] = {"genre": cfg["genre"], "mechanics": [m["id"] for m in cfg["mechanics"]]}
    t = time.perf_counter()
    scene_rel, build_errs = build_scene(plan, out_dir, exe, log_dir)
    timings["build_s"] = round(time.perf_counter() - t, 3)
    rep.update({"scene": scene_rel, "build_validation_errors": build_errs})
    t = time.perf_counter()
    rep["walk"] = walk_check(scene_rel, exe, log_dir)
    timings["walk_s"] = round(time.perf_counter() - t, 3)
    cfg_path = os.path.join(gate_dir, "gate.json")
    with open(cfg_path, "w", encoding="utf-8") as f:
        json.dump(gate_config(plan, scene_rel, gpu_budget_ms), f, indent=1)
    t = time.perf_counter()
    v = qg.run_gate(cfg_path, exe, os.path.join(log_dir, "gate"), tag="first")
    timings["gate_s"] = round(time.perf_counter() - t, 3)
    rep["gate_first"] = rf.summary(v)
    rep["gate_first_detail"] = {k: c["metrics"] for k, c in v["categories"].items()}
    final = v
    if not v["pass"]:
        t = time.perf_counter()
        r = rf.refine(cfg_path, exe, os.path.join(log_dir, "refine"), [], max_iter)
        timings["refine_s"] = round(time.perf_counter() - t, 3)
        rep["refine"] = {k: r[k] for k in ("iterations", "steps", "history", "accepted_fixes", "fixed")}
        if r["accepted_fixes"]:
            save_fixes(scene_rel, r["accepted_fixes"], exe, log_dir)
            t = time.perf_counter()
            final = qg.run_gate(cfg_path, exe, os.path.join(log_dir, "gate"), tag="saved")
            timings["gate_saved_s"] = round(time.perf_counter() - t, 3)
        else:
            final = r["final_detail"]
    rep["gate_final"] = rf.summary(final)
    rep["captures"] = [c["capture"] for c in final["categories"]["exposure"]["metrics"].get("captures", [])]
    timings["slice_total_s"] = round(time.perf_counter() - t_all, 3)
    if seed_defect:
        t = time.perf_counter()
        d = seeded_defect(plan)
        r = rf.refine(cfg_path, exe, os.path.join(log_dir, "seeded"), d, max_iter)
        timings["seeded_refine_s"] = round(time.perf_counter() - t, 3)
        rep["seeded"] = {"defect": d, "iterations": r["iterations"], "scores": [h["score"] for h in r["history"]],
                         "final": r["final"], "fixed": r["fixed"], "steps": r["steps"]}
    rep["timings"] = timings
    rep["pass"] = final["pass"]
    if project:
        rep["active_scene"] = set_active_scene(project, scene_rel)
    text = json.dumps(rep, indent=1, ensure_ascii=False)  # repo-relative paths only (no user folders)
    bases = ([project] if project else []) + [REPO]
    roots = [r for b in bases for r in (json.dumps(b + os.sep)[1:-1], (b + "/").replace("\\", "/"))]
    for root in roots:
        text = text.replace(root, "")
    with open(os.path.join(gate_dir, "report.json"), "w", encoding="utf-8") as f:
        f.write(text)
    return rep


def self_test():
    text = ("# Game Brief: Test Bunker\n**Pitch:** escape a dark bunker\n## Core loop\n- turn the valve, open the door\n"
            "## Build hints\n- zones: 3\n- seed: 3\n")
    p1 = sp.make_plan(sp.parse_brief(text))
    p2 = sp.make_plan(sp.parse_brief(text))
    assert p1 == p2, "plan must be deterministic"
    assert p1["archetype"] == "interior" and len(p1["zones"]) == 3, (p1["archetype"], p1["zones"])
    assert {z["objective"] for z in p1["zones"]} <= {"valve", "door"}, p1["zones"]
    ids = [e["id"] for e in p1["entities"]]
    assert len(ids) == len(set(ids)) and "Player" in ids and all(v in ids for v in p1["views"])
    assert all(t in ids for t in p1["objectives"])
    missing, n = qg.missing_colliders(p1["entities"], {"exempt_tags": ["decor"]})
    assert not missing and n > 10, (missing, n)
    ext = sp.make_plan(sp.parse_brief("# Game Brief: Isle\n**Pitch:** 안개 낀 섬에서 등대 부품을 수집\n"))
    assert ext["archetype"] == "exterior" and ext["zones"][0]["objective"] == "collect", ext["zones"]
    assert ext["mood"]["weather"] == "fog" and "archetype" in ext["guessed"]
    d = seeded_defect(p1)
    assert d[-1]["value"]["parent"] == "SeedStack"
    with tempfile.TemporaryDirectory() as d:
        manifest = os.path.join(d, "yunreal.project.json")
        with open(manifest, "w", encoding="utf-8") as f:
            json.dump({"name": "T", "default_scene": "scenes/main.yun.scene.json", "x": 1}, f)
        out = os.path.join(d, "scenes", "slice01")
        assert qa_dirs(d, out) == (out, out), "a project without design/ keeps the old layout"
        os.makedirs(os.path.join(d, "design", "tuning"))
        assert qa_dirs(d, out) == (os.path.join(d, "design", "tuning"), os.path.join(d, "qa", "gates", "slice01"))
        assert set_active_scene(d, rel(out) + "/s.yun.scene.json") == "scenes/slice01/s.yun.scene.json"
        with open(manifest, encoding="utf-8") as f:
            m = json.load(f)
        assert m["active_scene"] == "scenes/slice01/s.yun.scene.json" and m["x"] == 1, m
        brief = os.path.join(d, "design", "brief.md")
        with open(brief, "w", encoding="utf-8") as f:
            f.write("# Game Brief: T\n\n## Fun mechanics\n\n## Build hints\n")
        tuning = os.path.join(d, "design", "tuning")
        with open(os.path.join(tuning, "fun_tuning.json"), "w", encoding="utf-8") as f:
            f.write("{}\n")
        assert fun.apply(brief, tuning)["mechanics"], "the {} placeholder must be filled"
    fun.self_test()
    print("brief_to_slice self-test OK")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--brief")
    ap.add_argument("--out", help="slice folder inside the repository or a game project (MCP allowed roots)")
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--seed-defect", action="store_true")
    ap.add_argument("--max-iter", type=int, default=3)
    ap.add_argument("--gpu-budget-ms", type=float, default=6.0)
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.brief or not a.out:
        ap.error("--brief and --out are required")
    try:
        r = brief_to_slice(a.brief, a.out, a.exe, a.seed_defect, a.max_iter, a.gpu_budget_ms)
    except (RuntimeError, OSError, KeyError) as e:
        import traceback
        traceback.print_exc()
        print(json.dumps({"pass": False, "error": str(e)}))
        return 2
    print(json.dumps({"slice": r["scene"], "first": r["gate_first"]["score"], "final": r["gate_final"]["score"],
                      "pass": r["pass"], "walk_m": r["walk"]["moved_m"], "timings": r["timings"],
                      "seeded": {k: r["seeded"][k] for k in ("scores", "fixed", "iterations")} if "seeded" in r else None},
                     ensure_ascii=False))
    return 0 if r["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
