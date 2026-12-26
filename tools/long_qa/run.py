#!/usr/bin/env python3
"""Quality gate v2: drive a live scene for 60 s and score four axes (visual, consistency, physics, action).

  python -P tools/long_qa/run.py --scenario tools/long_qa/scenarios/upsilon_core.json [--out <dir>]
  python -P tools/long_qa/run.py --scenario ... --fault floor_gone      # inject one defect (must FAIL)
  python -P tools/long_qa/run.py --scenario ... --matrix --clean-runs 5 # every fault once + false-fail rate
  python -P tools/long_qa/run.py --self-test                            # judgement only, no GPU
Exit code: 0 pass, 1 fail, 2 could not run. Needs the release player. The engine is driven through MCP only:
sim.playtest (scripted key replay), interact.input, character.drive, scene.save_delta / load_delta,
physics.stats, scene.inspect and render.capture_aov.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import math
import os
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)
import axes  # noqa: E402
import faults  # noqa: E402
import props  # noqa: E402


def _quality_gate():
    spec = importlib.util.spec_from_file_location("quality_gate", os.path.join(REPO, "scripts", "quality_gate.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


qg = _quality_gate()


def rel(path):
    return os.path.relpath(path, REPO).replace("\\", "/")


class Run:
    def __init__(self, scenario, exe, out, fault=None):
        self.sc, self.out, self.fault = scenario, os.path.abspath(out), fault
        self.dt = scenario.get("fixed_dt", 1.0 / 60.0)
        self.seed = scenario.get("seed", 42)
        self.chunk = scenario.get("sample_steps", 12)
        self.limits = dict(axes.DEFAULT_LIMITS, **scenario.get("visual_limits", {}))
        shutil.rmtree(self.out, ignore_errors=True)
        os.makedirs(self.out)
        self.rows, self.events, self.metrics = [], [], []
        self.steps = 0
        self.s = qg.Session(exe, scenario["scene"], os.path.join(self.out, "player.log"),
                            scenario.get("width", 1280), scenario.get("height", 720))
        b = scenario["bounds"]
        self.phys = axes.PhysicsMonitor(b["min"], b["max"], scenario.get("max_speed", 20.0))
        self.ref_frames, self.saved = {}, None

    # ---- engine helpers ---------------------------------------------------------------------
    def state(self):
        return axes.snapshot(qg.entities(self.s))

    def render_tick(self):
        """SkinnedCharacter paths and the CameraDirector advance when a frame is rendered, by the sim time
        since the last one; scenes that use them set "render_tick"."""
        if self.sc.get("render_tick"):
            self.s.call("render.profile_frame", {"frames": 1, "camera_entity": self.sc["views"][0]})

    def status_fields(self, specs):
        """[[tool, [key or index, ...]], ...] -> {label: value}: state that lives outside the components."""
        out = {}
        for tool, path in specs:
            value = self.s.call(tool)
            for key in path:
                value = value[key] if isinstance(value, dict) or -len(value) <= key < len(value) else None
                if value is None:
                    break
            out[f"{tool}:{'.'.join(map(str, path))}"] = value
        return out

    def sample(self, steps):
        self.render_tick()
        self.steps += steps
        state = self.state()
        self.phys.sample(state, self.s.call("physics.stats"), steps, self.dt)
        return state

    def keys(self, keys, steps):
        r = self.s.call("sim.playtest", {"max_steps": steps, "fixed_dt": self.dt, "seed": self.seed,
                                         "tracked_entity_id": self.sc.get("player") or self.sc["tracked"],
                                         "replay": {"events": [{"step": 0, "keys_down": keys}]}})
        if r["completed_steps"] != steps:
            raise RuntimeError(f"playtest ran {r['completed_steps']} of {steps} steps")

    def advance(self, action, steps):
        """Run one action for `steps` fixed steps in sample chunks; returns the last state."""
        kind, done, first, state = action["do"], 0, True, None
        while done < steps:
            n = min(self.chunk, steps - done)
            if kind == "interact":
                drag = action.get("drag", [0, 0])
                # A throw releases: sending the grab press with it would pick the prop up again in the same step.
                throw = action.get("throw", False)
                grab = action.get("grab", True) and not throw
                r = self.s.call("interact.input", {"grab_held": grab, "grab_pressed": grab and first,
                                                   "throw_pressed": throw and first,
                                                   "drag_dx": drag[0], "drag_dy": drag[1], "steps": n,
                                                   "fixed_dt": self.dt})
                self.events += r.get("events", [])
                self.ev.extend(r.get("events", []))
            else:
                self.keys(action.get("keys", []), n)
            done, first = done + n, False
            state = self.sample(n)
        return state

    def capture(self, cameras, tag):
        out = {}
        for cam in cameras:
            r = self.s.call("render.capture_aov", {"width": self.sc.get("width", 1280), "height": self.sc.get("height", 720),
                                                   "aovs": ["lit"], "frames": self.sc.get("capture_frames", 32),
                                                   "output_dir": rel(os.path.join(self.out, "cap", tag, cam)),
                                                   "camera_entity": cam})
            path = r[0] if os.path.isabs(r[0]) else os.path.join(REPO, r[0])
            if self.fault:
                self.fault.on_capture(path, tag, cam)
            out[cam] = (path, axes.load_rgb(path))
        return out

    def check_views(self, tag):
        """Axis 1 on every observer camera (plus the player view); static views must also match t=0."""
        frames = self.capture(self.sc["views"], tag)
        for cam, (path, img) in frames.items():
            ref = self.ref_frames.get(cam)
            rows, stats = axes.check_frame(img, ref[1] if ref else None, f"{cam}@{tag}", self.limits)
            self.rows += rows
            row = {"t": round(self.steps * self.dt, 1), "tag": tag, "camera": cam, "capture": rel(path), **stats}
            if ref is None:
                self.ref_frames[cam] = (img, stats)
            elif cam in self.sc.get("static_views", []):
                check, mean, changed = axes.check_stability(img, ref[0], f"{cam}@{tag}", self.limits)
                self.rows.append(check)
                row.update({"block_diff": mean, "changed_blocks": changed})
            self.metrics.append(row)

    def view_match(self, before, after, label):
        for cam, (_, img) in after.items():
            check, mean, changed = axes.check_stability(before[cam][1], img, f"{label} {cam}", self.limits,
                                                        f"consistency_{label}_view")
            self.rows.append(check)
            self.metrics.append({"t": round(self.steps * self.dt, 1), "tag": label, "camera": cam,
                                 "block_diff": mean, "changed_blocks": changed})

    # ---- the timeline ---------------------------------------------------------------------------
    def action(self, a):
        if self.fault:
            a = self.fault.on_action(self, a)
        kind, name = a["do"], a["name"]  # after the fault: a dropped input changes what runs
        steps = int(round(a.get("seconds", 0) / self.dt))
        self.ev = []
        before = self.state()
        if kind in ("keys", "interact", "wait"):
            after = self.advance(a, steps)
        elif kind == "drive":
            self.s.call("character.drive", a["args"])
            after = self.advance({"do": "keys"}, steps)
        elif kind == "tool":
            self.s.call(a["tool"], a.get("args", {}))
            after = self.advance({"do": "keys"}, steps)
        elif kind == "look":
            self.s.call("camera.look", a["args"])
            after = self.advance({"do": "keys"}, steps)
        elif kind == "rotate_return":
            return self.rotate_return(a, steps)
        elif kind == "save":
            return self.save()
        elif kind == "load":
            return self.load()
        elif kind == "capture":
            return self.check_views(name)
        else:
            raise RuntimeError(f"unknown action {kind}")
        self.rows += axes.check_action(name, a, before, after, self.ev)
        for ex in a.get("status", []):  # {"tool", "path", "equals"}
            (label, got), = self.status_fields([[ex["tool"], ex["path"]]]).items()
            self.rows.append((got == ex["equals"], f"action_{name}", f"{label} = {got}, expected {ex['equals']}"))

    def rotate_return(self, a, steps):
        """Turn the camera away and back with the same input length; the world and the view must match."""
        views = a.get("views", [self.sc["player"]] if self.sc.get("player") else self.sc["views"][:1])
        before, shot = self.state(), self.capture(views, a["name"] + "_before")
        half = steps // 2
        if "look" in a:
            self.s.call("camera.look", {"yaw_delta_deg": a["look"]})
            self.advance({"do": "keys"}, half)
        else:
            self.advance({"do": "keys", "keys": [a.get("turn", "e")]}, half)
        # The view must really have turned away, otherwise "came back" proves nothing.
        away = self.capture(views, a["name"] + "_away")
        changed = max(axes.block_diff(shot[c][1], away[c][1])[1] for c in views)
        self.rows.append((changed > 0.05, f"action_{a['name']}_turned", f"changed blocks while turned {changed:.3f}"))
        if "look" in a:
            self.s.call("camera.look", {"yaw_delta_deg": -a["look"]})
            self.advance({"do": "keys"}, half)
        else:
            self.advance({"do": "keys", "keys": [a.get("back", "q")]}, half - (self.fault.drop_back_steps(a) if self.fault else 0))
        if self.fault:
            self.fault.during_rotate(self)
        self.advance({"do": "keys"}, a.get("settle_steps", 30))
        after = self.state()
        ignore = set(a.get("ignore", []))  # things that move on their own (walking characters)
        self.rows += axes.compare_states({k: v for k, v in before.items() if k not in ignore},
                                         {k: v for k, v in after.items() if k not in ignore}, label="consistency_rotate")
        self.view_match(shot, self.capture(views, a["name"] + "_after"), "rotate")

    def save(self):
        path = os.path.join(self.out, "save.delta.json")
        self.s.call("scene.save_delta", {"path": path.replace("\\", "/")})
        shot = self.capture(self.sc.get("save_views", self.sc["views"][:2]), "at_save")
        self.saved = (path, self.state(), shot, self.status_fields(self.sc.get("status_fields", [])))

    def load(self):
        path, state, shot, status = self.saved
        if self.fault:
            self.fault.on_saved_file(path)
        self.s.call("scene.load_delta", {"path": path.replace("\\", "/")})
        if self.fault:
            self.fault.after_load(self)
        # Judge before stepping: the loaded world must be the saved one, not one that settled back.
        self.rows += axes.compare_states(state, self.state(), label="consistency_load")
        self.view_match(shot, self.capture(list(shot), "after_load"), "load")
        for label, got in self.status_fields(self.sc.get("status_fields", [])).items():
            self.rows.append((got == status[label], "consistency_load_status", f"{label}: saved {status[label]}, loaded {got}"))
        self.phys.prev = None  # the load itself teleports bodies back
        self.advance({"do": "keys"}, self.sc.get("load_settle_steps", 60))
        self.rows += axes.compare_states(state, self.state(), tol_pos=0.05, tol_rot=2.0, label="consistency_load_settled")

    def execute(self):
        t0 = time.time()
        try:
            qg.apply_ops(self.s, self.sc.get("setup", []) + props.prop_ops(self.sc.get("props", []), self.sc.get("prop_defaults")))
            self.ev = []
            self.advance({"do": "keys"}, self.sc.get("settle_steps", 60))
            self.check_views("t0")
            checkpoints = sorted(self.sc.get("checkpoints_s", [30, 60]))
            for a in self.sc["actions"]:
                self.action(a)
                while checkpoints and self.steps * self.dt >= checkpoints[0] - 1e-6:
                    self.check_views(f"t{int(checkpoints.pop(0))}")
            rest = int(round(self.sc.get("duration_s", 60) / self.dt)) - self.steps
            if rest > 0:  # pad to the full horizon with idle simulation
                before = self.state()
                self.ev = []
                self.rows += axes.check_action("idle_tail", self.sc.get("tail", {}), before,
                                               self.advance({"do": "keys"}, rest), [])
            for t in checkpoints:
                self.check_views(f"t{int(t)}")
            # geometric clipping the engine counts itself (camera inside walls): [[tool, path, max], ...]
            for tool, path, limit in self.sc.get("visual_status", []):
                (label, got), = self.status_fields([[tool, path]]).items()
                self.rows.append((got is not None and got <= limit, "visual_geometry_clipping",
                                  f"{label} = {got}, limit {limit}"))
            errors = self.s.validation_errors()
        finally:
            self.s.close()
        self.rows.append((errors == 0, "visual_vulkan_validation", f"{errors} validation errors"))
        self.rows += self.phys.rows(self.sc.get("duration_s", 60), self.dt)
        result = {"scene": self.sc["scene"], "fault": self.fault.name if self.fault else None,
                  "sim_seconds": round(self.steps * self.dt, 2), "elapsed_s": round(time.time() - t0, 1),
                  "axes": axes.verdict(self.rows)}
        result["pass"] = all(v["pass"] for v in result["axes"].values())
        result["score"] = round(sum(v["score"] for v in result["axes"].values()) / len(axes.AXES), 2)
        with open(os.path.join(self.out, "gate.json"), "w", encoding="utf-8") as f:
            json.dump(dict(result, rows=[list(r) for r in self.rows], metrics=self.metrics,
                           physics_trace=self.phys.trace), f, indent=1, ensure_ascii=False)
        return result


def run_once(scenario, exe, out, fault_name=None):
    fault = faults.make(fault_name, scenario) if fault_name else None
    return Run(scenario, exe, out, fault).execute()


def summary(r):
    return {"scene": r["scene"], "fault": r["fault"], "pass": r["pass"], "score": r["score"],
            "sim_s": r["sim_seconds"], "elapsed_s": r["elapsed_s"],
            "axes": {k: {"pass": v["pass"], "score": v["score"], "checks": v["checks"],
                         "failures": [f"{f['code']}: {f['detail']}" for f in v["failures"]][:6]}
                     for k, v in r["axes"].items()}}


def matrix(scenario, exe, out, clean_runs):
    """Every fault must fail on its own axis; every clean run must pass."""
    report = {"clean": [], "faults": []}
    for i in range(clean_runs):
        r = run_once(scenario, exe, os.path.join(out, f"clean{i + 1}"))
        report["clean"].append(summary(r))
        print(f"clean {i + 1}: pass={r['pass']} score={r['score']}", flush=True)
    for name in scenario.get("faults", {}):
        r = run_once(scenario, exe, os.path.join(out, name), name)
        spec = scenario["faults"][name]
        axis = spec.get("axis")
        caught = r["pass"] if spec.get("control") else not r["pass"] and not r["axes"][axis]["pass"]
        report["faults"].append(dict(summary(r), expected_axis=axis, caught=caught))
        print(f"fault {name}: caught={caught} ({axis})", flush=True)
    report["false_fails"] = sum(not c["pass"] for c in report["clean"])
    report["missed_faults"] = [f["fault"] for f in report["faults"] if not f["caught"]]
    report["pass"] = not report["false_fails"] and not report["missed_faults"]
    with open(os.path.join(out, "matrix.json"), "w", encoding="utf-8") as f:
        json.dump(report, f, indent=1, ensure_ascii=False)
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--scenario")
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--out", default=os.path.join(REPO, "build", "long_qa"))
    ap.add_argument("--fault", help="name of an entry in the scenario's \"faults\"")
    ap.add_argument("--matrix", action="store_true")
    ap.add_argument("--clean-runs", type=int, default=3)
    ap.add_argument("--sheet", action="store_true", help="also write sheet.jpg (first and last time, up to 8 frames)")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        axes.self_test()
        faults.self_test()
        props.self_test()
        return 0
    if not a.scenario:
        ap.error("--scenario is required")
    try:
        with open(a.scenario, encoding="utf-8") as f:
            sc = json.load(f)
        os.makedirs(a.out, exist_ok=True)
        if a.matrix:
            r = matrix(sc, a.exe, a.out, a.clean_runs)
            print(json.dumps({k: r[k] for k in ("pass", "false_fails", "missed_faults")}))
        else:
            out = os.path.join(a.out, a.fault or "gate")
            r = run_once(sc, a.exe, out, a.fault)
            if a.sheet:
                qg.write_sheet(os.path.join(out, "gate.json"), os.path.join(out, "sheet.jpg"))
            print(json.dumps(summary(r), indent=1, ensure_ascii=False))
    except (RuntimeError, OSError, KeyError, ValueError) as e:
        print(json.dumps({"pass": False, "error": f"{type(e).__name__}: {e}"}))
        return 2
    return 0 if r["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
