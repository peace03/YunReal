#!/usr/bin/env python3
"""Scene quality gate (item 215, Phase E5): one JSON verdict with a single 0-100 score.

Starts `yunreal_player --mcp` on a scene (optionally applies a defect patch to the live world) and
measures, through engine MCP tools only:
  budget     render.profile_frame: GPU ms (median of single-frame samples, robust to CPU validation
             overhead) and frame p50 against the config budget; GPU ms per pass for the fix rules
  sightline  level.sightline pairs (visible fraction, screen occupancy, first_blocker)
  colliders  scene.inspect: visible solid meshes (size limits, exempt tags) with no Collider on the
             entity or an ancestor (cube primitives sized from the scale chain; other meshes need a
             `bounds` hint in the config)
  exposure   render.capture_aov lit captures: share of crushed-black and clipped-white pixels
  validation Vulkan validation errors (player stderr + profile_frame)
Each category gives pass + a 0-1 sub-score; the score is the weighted mean x 100.

  python -P scripts/quality_gate.py --config scripts/quality_gates/upsilon_core.json [--defect <patch.json>] [--out <dir>]
  python -P scripts/quality_gate.py --self-test
--sheet adds <out>/sheet.jpg (scripts/contact_sheet.py).
Exit code: 0 pass, 1 fail, 2 could not run. The verdict is printed and written to <out>/gate.json.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import statistics
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
DEFAULT_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
WEIGHTS = {"budget": 30, "sightline": 25, "colliders": 20, "exposure": 15, "validation": 10}


def vk_env():
    env = dict(os.environ)
    sdk = env.get("VULKAN_SDK") or ""
    root = os.path.join(env.get("LOCALAPPDATA", ""), "YunReal", "VulkanSDK")
    if not sdk and os.path.isdir(root):
        sdk = os.path.join(root, sorted(os.listdir(root))[-1])
    if sdk and os.path.isdir(os.path.join(sdk, "Bin")):
        env["VK_ADD_LAYER_PATH"] = os.path.join(sdk, "Bin")
        env["PATH"] = os.path.join(sdk, "Bin") + os.pathsep + env.get("PATH", "")
    return env


def project_root(path):
    """Folder of the external game project (yunreal.project.json) that holds `path`, else None."""
    d = os.path.abspath(path)
    while os.path.dirname(d) != d:
        if os.path.isfile(os.path.join(d, "yunreal.project.json")):
            return d
        d = os.path.dirname(d)
    return None


def player_path(path):
    """How a path is handed to the player: relative inside the repository, else absolute."""
    a = os.path.abspath(path)
    try:
        r = os.path.relpath(a, REPO)
    except ValueError:  # another drive
        r = ".."
    return (a if r == ".." or r.startswith(".." + os.sep) else r).replace("\\", "/")


class Session:
    """One player process speaking MCP JSON-RPC over stdio."""

    def __init__(self, exe, scene, log_path, width=1920, height=1080, validation=True, *, hide_window=False):
        os.makedirs(os.path.dirname(log_path), exist_ok=True)
        self.log_path = log_path
        self.log = open(log_path, "w", encoding="utf-8", errors="replace")
        cmd = [os.path.abspath(exe), "--mcp", "--scene", scene, "--width", str(width), "--height", str(height)]
        if not validation:
            cmd.append("--no-validation")
        project = project_root(os.path.join(REPO, scene))
        if project:  # the engine's path guard then allows that one project folder, nothing else
            cmd += ["--project", project]
        self.p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1, env=vk_env(),
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0) if hide_window else 0)
        self.i = 0
        self.rpc("initialize", {})

    def rpc(self, method, params):
        self.i += 1
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.i, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited, see {self.log_path}")
        return json.loads(line)

    def call(self, tool, args=None):
        r = self.rpc("tools/call", {"name": tool, "arguments": args or {}})
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if res.get("isError", True):
            raise RuntimeError(f"{tool}: {text[:400]} {r.get('error')}")
        return json.loads(text) if text[:1] in "{[" else text

    def validation_errors(self):
        if not self.log.closed:
            self.log.flush()
        with open(self.log_path, encoding="utf-8", errors="replace") as f:
            return sum(1 for line in f if "VUID" in line or "Validation Error" in line)

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(timeout=180)
        finally:
            self.log.close()


# ---- world model from scene.inspect ---------------------------------------------------------

def entities(session):
    return session.call("scene.inspect", {})["entities"]


def index_of(ents):
    return {e["id"]: i for i, e in enumerate(ents)}


def to_patch(ops, ents):
    """Entity-addressed ops {"op", "entity", "path", "value"} -> RFC 6902 on the live world."""
    idx = index_of(ents)
    out = []
    for op in ops:
        o = {k: v for k, v in op.items() if k != "entity"}
        if "entity" in op:
            o["path"] = f"/entities/{idx[op['entity']]}{op.get('path', '')}"
        elif op.get("op") == "add" and op.get("path") == "/entities/-" and "id" in op.get("value", {}):
            idx[op["value"]["id"]] = len(idx)  # later ops in the same patch may address the new entity
        out.append(o)
    return out


def apply_ops(session, ops):
    if ops:
        session.call("scene.patch", {"patch": to_patch(ops, entities(session))})


def world_boxes(ents, hints=None):
    """Axis-aligned world centre / size per entity (rotation ignored; cube primitives and hinted meshes)."""
    hints = hints or {}
    by_id = {e["id"]: e for e in ents}
    memo = {}

    def chain(eid):
        if eid in memo:
            return memo[eid]
        e = by_id[eid]
        t = e.get("components", {}).get("Transform", {})
        pos, scl = t.get("position", [0, 0, 0]), t.get("scale", [1, 1, 1])
        parent = e.get("parent")
        if parent in by_id:
            ppos, pscl = chain(parent)
            pos = [ppos[k] + pscl[k] * pos[k] for k in range(3)]
            scl = [pscl[k] * scl[k] for k in range(3)]
        memo[eid] = (pos, scl)
        return memo[eid]

    boxes = {}
    for e in ents:
        mr = e.get("components", {}).get("MeshRenderer")
        if not mr:
            continue
        pos, scl = chain(e["id"])
        base = [1.0, 1.0, 1.0] if mr.get("mesh") == "procedural://cube" else hints.get(mr.get("mesh"))
        if base is None:
            continue
        boxes[e["id"]] = {"center": pos, "size": [abs(base[k] * scl[k]) for k in range(3)], "visible": mr.get("visible", True)}
    return boxes, by_id


def missing_colliders(ents, cfg):
    c = cfg.get("colliders", {})
    min_ext, min_thick = c.get("min_extent_m", 0.3), c.get("min_thickness_m", 0.1)
    exempt = set(c.get("exempt_tags", ["decor", "no_collider", "vfx"]))
    boxes, by_id = world_boxes(ents, c.get("bounds", {}))
    missing, candidates = [], 0
    for eid, b in boxes.items():
        if not b["visible"] or max(b["size"]) < min_ext or min(b["size"]) < min_thick:
            continue
        cur, covered, tags = eid, False, set()
        while cur in by_id:
            comps = by_id[cur].get("components", {})
            tags |= set(by_id[cur].get("tags", []))
            col = comps.get("Collider")
            if col and not col.get("is_trigger", False):
                covered = True
            cur = by_id[cur].get("parent")
        if tags & exempt:
            continue
        candidates += 1
        if not covered:
            missing.append({"entity": eid, "center": b["center"], "size": b["size"], "parent": by_id[eid].get("parent")})
    return missing, candidates


# ---- measurements ---------------------------------------------------------------------------

def measure_budget(s, cfg):
    prof = cfg.get("profile", {})
    cam = cfg.get("camera")
    args = {"frames": prof.get("frames", 120), "warmup_frames": prof.get("warmup_frames", 120)}
    if cam:
        args["camera_entity"] = cam
    long = s.call("render.profile_frame", args)
    gpu, passes = [], {}
    for _ in range(prof.get("samples", 7)):
        a = {"frames": 1}
        if cam:
            a["camera_entity"] = cam
        one = s.call("render.profile_frame", a)
        gpu.append(one.get("total_gpu_ms", 0.0))
        per = {}
        for ps in one.get("passes", []):
            per[ps["pass_name"]] = per.get(ps["pass_name"], 0.0) + ps["gpu_time_ms"]
        for k, v in per.items():
            passes.setdefault(k, []).append(v)
    b = cfg.get("budget", {})
    m = {"gpu_ms": round(statistics.median(gpu), 4), "p50_ms": long.get("p50_ms"), "p99_ms": long.get("p99_ms"),
         "passes": {k: round(statistics.median(v), 4) for k, v in passes.items()},
         "validation_errors_profile": long.get("validation_errors", 0)}
    over = []
    for key in ("gpu_ms", "p50_ms"):
        if key in b and m.get(key) is not None and m[key] > b[key]:
            over.append({"code": "budget_" + key, "metric": key, "value": m[key], "limit": b[key]})
    ratio = max([m[k] / b[k] for k in ("gpu_ms", "p50_ms") if k in b and m.get(k)] or [0.0])
    score = 1.0 if ratio <= 1.0 else max(0.0, 1.0 - 2.0 * (ratio - 1.0))
    return {"pass": not over, "score": round(score, 4), "metrics": m, "failures": over}


def measure_sightline(s, cfg):
    pairs = cfg.get("sightlines", [])
    if not pairs:
        return {"pass": True, "score": 1.0, "metrics": {}, "failures": []}
    r = s.call("level.sightline", {"pairs": pairs, "width": cfg.get("width", 1920), "height": cfg.get("height", 1080)})
    fails, scores, rows = [], [], []
    for pair, res in zip(pairs, r["results"]):
        mv = pair.get("min_visible", 0.5)
        sc = min(1.0, res["visible_fraction"] / mv) if mv > 0 else 1.0
        if not res["in_frustum"]:
            sc = 0.0
        scores.append(sc)
        rows.append({k: res[k] for k in ("label", "visible_fraction", "screen_occupancy", "first_blocker", "framing", "pass")})
        if not res["pass"]:
            fails.append({"code": "sightline", "target": res["label"], "metric": "visible_fraction", "value": res["visible_fraction"],
                          "limit": mv, "first_blocker": res["first_blocker"], "from": pair["from"], "to": pair["target"]})
    return {"pass": not fails, "score": round(sum(scores) / len(scores), 4), "metrics": {"pairs": rows}, "failures": fails}


def measure_colliders(s, cfg, ents=None):
    ents = ents or entities(s)
    missing, n = missing_colliders(ents, cfg)
    fails = [{"code": "missing_collider", "target": m["entity"], "metric": "collider", "value": 0, "limit": 1, "size": m["size"]}
             for m in missing]
    score = 1.0 if n == 0 else max(0.0, 1.0 - 4.0 * len(missing) / n)
    return {"pass": not missing, "score": round(score, 4), "metrics": {"candidates": n, "missing": len(missing)}, "failures": fails}


def image_stats(path):
    import numpy as np
    from PIL import Image
    a = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32)
    luma = 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]
    return {"mean_luma": round(float(luma.mean()) / 255.0, 4), "black_frac": round(float((luma <= 4).mean()), 4),
            "white_frac": round(float((a.min(axis=2) >= 250).mean()), 4)}


def measure_exposure(s, cfg, out_dir, tag):
    caps = cfg.get("captures", [])
    if not caps:
        return {"pass": True, "score": 1.0, "metrics": {}, "failures": []}
    e = cfg.get("exposure", {})
    max_black, max_white = e.get("max_black_frac", 0.3), e.get("max_white_frac", 0.02)
    rows, fails, scores = [], [], []
    for c in caps:
        rel = os.path.abspath(os.path.join(out_dir, "cap", tag, c["camera"])).replace("\\", "/")
        r = s.call("render.capture_aov", {"width": cfg.get("width", 1920), "height": cfg.get("height", 1080), "aovs": ["lit"],
                                          "frames": c.get("frames", 48), "output_dir": rel, "camera_entity": c["camera"]})
        path = r[0] if os.path.isabs(r[0]) else os.path.join(REPO, r[0])
        st = image_stats(path)
        st.update({"camera": c["camera"], "capture": os.path.abspath(path)})
        rows.append(st)
        sc = 1.0
        if st["black_frac"] > max_black:
            sc -= min(1.0, (st["black_frac"] - max_black) * 2)
            fails.append({"code": "exposure_black", "target": c["camera"], "metric": "black_frac", "value": st["black_frac"], "limit": max_black})
        if st["white_frac"] > max_white:
            sc -= min(1.0, (st["white_frac"] - max_white) * 5)
            fails.append({"code": "exposure_white", "target": c["camera"], "metric": "white_frac", "value": st["white_frac"], "limit": max_white})
        scores.append(max(0.0, sc))
    return {"pass": not fails, "score": round(sum(scores) / len(scores), 4), "metrics": {"captures": rows}, "failures": fails}


def combine(cats):
    total = sum(WEIGHTS[k] * cats[k]["score"] for k in cats) / sum(WEIGHTS[k] for k in cats)
    fails = [dict(f, category=k) for k, c in cats.items() for f in c["failures"]]
    return {"score": round(100.0 * total, 2), "pass": all(c["pass"] for c in cats.values()), "failures": fails}


def evaluate(s, cfg, out_dir, tag="gate"):
    t0 = time.time()
    cats = {"colliders": measure_colliders(s, cfg), "sightline": measure_sightline(s, cfg),
            "budget": measure_budget(s, cfg), "exposure": measure_exposure(s, cfg, out_dir, tag)}
    errs = s.validation_errors() + int(cats["budget"]["metrics"].get("validation_errors_profile") or 0)
    cats["validation"] = {"pass": errs == 0, "score": 1.0 if errs == 0 else 0.0, "metrics": {"errors": errs},
                          "failures": [] if errs == 0 else [{"code": "validation", "metric": "errors", "value": errs, "limit": 0}]}
    v = combine(cats)
    v.update({"categories": cats, "elapsed_s": round(time.time() - t0, 1)})
    return v


def self_test():
    ents = [
        {"id": "Wall", "tags": ["static"], "components": {"Transform": {"position": [0, 1, 0]}, "Collider": {"shape": "box"}}},
        {"id": "WallMesh", "parent": "Wall", "components": {"Transform": {"scale": [4, 2, 0.2]}, "MeshRenderer": {"mesh": "procedural://cube"}}},
        {"id": "Box", "components": {"Transform": {"position": [2, 0.5, 0], "scale": [1, 1, 1]}, "MeshRenderer": {"mesh": "procedural://cube"}}},
        {"id": "Sticker", "tags": ["decor"], "components": {"Transform": {"scale": [1, 1, 1]}, "MeshRenderer": {"mesh": "procedural://cube"}}},
        {"id": "Thin", "components": {"Transform": {"scale": [1, 1, 0.02]}, "MeshRenderer": {"mesh": "procedural://cube"}}},
    ]
    missing, n = missing_colliders(ents, {})
    assert n == 2 and [m["entity"] for m in missing] == ["Box"], (n, missing)
    boxes, _ = world_boxes(ents)
    assert boxes["WallMesh"]["center"] == [0, 1, 0] and boxes["WallMesh"]["size"] == [4, 2, 0.2]
    cats = {"budget": {"pass": True, "score": 1.0, "failures": []}, "colliders": {"pass": False, "score": 0.5, "failures": [{"code": "x"}]}}
    v = combine(cats)
    assert not v["pass"] and abs(v["score"] - 100 * (30 + 10) / 50) < 1e-9, v
    assert to_patch([{"op": "remove", "entity": "Box", "path": "/components/Collider"}], ents) == [{"op": "remove", "path": "/entities/2/components/Collider"}]
    print("quality_gate self-test OK")
    return 0


def run_gate(config_path, exe, out_dir, defect=None, tag="gate"):
    with open(config_path, encoding="utf-8") as f:
        cfg = json.load(f)
    os.makedirs(out_dir, exist_ok=True)
    s = Session(exe, cfg["scene"], os.path.join(out_dir, f"{tag}_player.log"), cfg.get("width", 1920), cfg.get("height", 1080))
    try:
        if defect:
            apply_ops(s, defect)
        v = evaluate(s, cfg, out_dir, tag)
    finally:
        s.close()
    v.update({"scene": cfg["scene"], "config": player_path(config_path)})
    return v


def write_sheet(report_path, out):
    """Labelled contact sheet of a gate.json's captures (needs PIL, like the exposure check)."""
    sys.path.append(os.path.join(REPO, "scripts"))  # also when loaded by path (tools/long_qa)
    import contact_sheet
    with open(report_path, encoding="utf-8") as f:
        contact_sheet.sheet(contact_sheet.from_report(json.load(f)), out)
    print(os.path.abspath(out), file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config")
    ap.add_argument("--defect", help="JSON list of entity-addressed patch ops applied to the live world first")
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--out", default=os.path.join(REPO, "build", "quality_gate"))
    ap.add_argument("--sheet", action="store_true", help="also write <out>/sheet.jpg")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.config:
        ap.error("--config is required")
    defect = None
    if a.defect:
        with open(a.defect, encoding="utf-8") as f:
            defect = json.load(f)
            defect = defect.get("ops", defect) if isinstance(defect, dict) else defect
    try:
        v = run_gate(a.config, a.exe, a.out, defect)
    except (RuntimeError, OSError, KeyError) as e:
        print(json.dumps({"pass": False, "error": str(e)}))
        return 2
    with open(os.path.join(a.out, "gate.json"), "w", encoding="utf-8") as f:
        json.dump(v, f, indent=1, ensure_ascii=False)
    if a.sheet:
        write_sheet(os.path.join(a.out, "gate.json"), os.path.join(a.out, "sheet.jpg"))
    print(json.dumps({k: v[k] for k in ("score", "pass", "failures", "elapsed_s")}, ensure_ascii=False))
    return 0 if v["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
