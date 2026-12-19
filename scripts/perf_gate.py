# Phase B2 frame-pacing regression gate: fixed-camera benchmarks through `yunreal_player --mcp`,
# P50 / P99 frame time, per-frame heap allocations and first-use stutter checked against budgets.
#   python -P scripts/perf_gate.py <budget.json> [--runs 3] [--exe <player>] [--out <dir>] [--only a,b]
#   python -P scripts/perf_gate.py --self-test
# Exit code 0 = every case within budget, 1 = a budget exceeded (each failure is printed),
# 2 = a case could not run (missing scene, player crash).
#
# budget.json:
# {"width": 1920, "height": 1080, "frames": 300, "warmup_frames": 24,
#  "cases": [{"name": "pathd_player", "scene": "<repo-relative scene>", "camera": "",
#             "steps": [{"tool": "scene.patch", "args": {...}}],   # optional pre-steps
#             "budget": {"p50_ms": 15.0, "p99_ms": 25.0, "p99_over_p50": 2.0, "max_ms": 50.0,
#                        "hitch_pct": 1.0, "heap_allocs_p99": 5000, "heap_bytes_p99": 8000000,
#                        "pipelines_steady": 0},
#             "first_use": {"frames": 60, "budget": {"max_ms": 100.0, "pipelines": 0}}}]}
# Every budget key is optional. Per-run values are reduced with the median over --runs (variants
# run in turn: A B A B ...), then compared. Times are machine-dependent: keep budgets per machine
# class; heap / pipeline counts are not.
import argparse
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, ".."))
DEFAULT_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")

# metric -> (report key or function, comparison)
STEADY_METRICS = {
    "p50_ms": lambda r: r["p50_ms"],
    "p95_ms": lambda r: r["p95_ms"],
    "p99_ms": lambda r: r["p99_ms"],
    "max_ms": lambda r: r["max_ms"],
    "p99_over_p50": lambda r: r["p99_ms"] / r["p50_ms"] if r["p50_ms"] > 0 else 0.0,
    "hitch_pct": lambda r: 100.0 * r["hitch_count"] / max(1, r["frames_sampled"]),
    "heap_allocs_p50": lambda r: r["heap_allocs_p50"],
    "heap_allocs_p99": lambda r: r["heap_allocs_p99"],
    "heap_allocs_max": lambda r: r["heap_allocs_max"],
    "heap_bytes_p99": lambda r: r["heap_bytes_p99"],
    "pipelines_steady": lambda r: r["pipelines_created"],
    "validation_errors": lambda r: r["validation_errors"],
}
FIRST_USE_METRICS = {
    "max_ms": lambda r: r["max_ms"],
    "p99_ms": lambda r: r["p99_ms"],
    "pipelines": lambda r: r["pipelines_created"],
    "pipeline_create_ms": lambda r: r["pipeline_create_ms"],
    "heap_allocs_max": lambda r: r["heap_allocs_max"],
}


class Player:
    def __init__(self, exe, cwd, scene, width, height, validation, log_path):
        cmd = [exe, "--mcp", "--scene", scene, "--width", str(width), "--height", str(height)]
        if not validation:
            cmd.append("--no-validation")
        self.log = open(log_path, "a", encoding="utf-8", errors="replace")
        self.p = subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                  text=True, encoding="utf-8", bufsize=1)
        self.ids = iter(range(1, 1 << 30))
        self.log_path = log_path
        self._send({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}})
        self.p.stdout.readline()

    def _send(self, msg):
        self.p.stdin.write(json.dumps(msg) + "\n")
        self.p.stdin.flush()

    def call(self, tool, args):
        self._send({"jsonrpc": "2.0", "id": next(self.ids), "method": "tools/call",
                    "params": {"name": tool, "arguments": args}})
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited during {tool} (see {self.log_path})")
        r = json.loads(line)
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if not res or res.get("isError"):
            raise RuntimeError(f"{tool} failed: {text or r.get('error')}")
        return text

    def close(self):
        try:
            self.p.stdin.close()
            self.p.wait(timeout=120)
        finally:
            self.log.close()


def gpu_background():
    time.sleep(3)  # previous player gone, clocks settled: sample the background only
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=20).stdout.strip()
        return int(out.splitlines()[0])
    except Exception:  # noqa: BLE001 - measurement metadata only
        return -1


def run_case(case, cfg, exe, out_dir, run_index):
    scene = os.path.join(REPO, case["scene"])
    if not os.path.isfile(scene):
        raise FileNotFoundError(f"scene not found: {case['scene']}")
    cwd = os.path.join(REPO, case.get("cwd") or ".")
    log = os.path.join(out_dir, f"{case['name']}_r{run_index}.log")
    bg = gpu_background()
    pl = Player(exe, cwd, scene, cfg.get("width", 1920), cfg.get("height", 1080), cfg.get("validation", False), log)
    result = {"gpu_background_pct": bg}
    try:
        pl.call("scene.load", {"scene_path": scene})
        for st in case.get("steps", []):
            pl.call(st["tool"], st.get("args", {}))
        cam = {"camera_entity": case["camera"]} if case.get("camera") else {}
        fu = case.get("first_use")
        if fu:
            # Right after load, before any warm-up: first-use pipeline / upload stutter.
            result["first_use"] = json.loads(pl.call("render.profile_frame", {
                "frames": fu.get("frames", 60), "warmup_frames": 0, "include_samples": True, **cam}))
        args = {"frames": cfg.get("frames", 300), "warmup_frames": cfg.get("warmup_frames", 24), **cam}
        if cfg.get("trace_dir"):
            args["trace_path"] = os.path.join(cfg["trace_dir"], f"{case['name']}_r{run_index}.trace.json")
        result["steady"] = json.loads(pl.call("render.profile_frame", args))
    finally:
        pl.close()
    return result


def reduce_runs(runs, metrics):
    out = {}
    for key, fn in metrics.items():
        vals = []
        for r in runs:
            try:
                vals.append(float(fn(r)))
            except (KeyError, TypeError):
                pass
        if vals:
            out[key] = statistics.median(vals)
    return out


def check(values, budget):
    """Returns the list of 'metric value > limit' failures."""
    fails = []
    for key, limit in budget.items():
        if key not in values:
            fails.append(f"{key}: not measured")
        elif values[key] > limit:
            fails.append(f"{key} {values[key]:.3f} > {limit}")
    return fails


def self_test():
    runs = [{"p50_ms": 10.0, "p95_ms": 12.0, "p99_ms": 20.0, "max_ms": 30.0, "hitch_count": 3, "frames_sampled": 300,
             "heap_allocs_p50": 10, "heap_allocs_p99": 50, "heap_allocs_max": 60, "heap_bytes_p99": 4000,
             "pipelines_created": 0, "validation_errors": 0},
            {"p50_ms": 11.0, "p95_ms": 13.0, "p99_ms": 40.0, "max_ms": 50.0, "hitch_count": 6, "frames_sampled": 300,
             "heap_allocs_p50": 12, "heap_allocs_p99": 70, "heap_allocs_max": 90, "heap_bytes_p99": 6000,
             "pipelines_created": 2, "validation_errors": 0},
            {"p50_ms": 12.0, "p95_ms": 14.0, "p99_ms": 25.0, "max_ms": 35.0, "hitch_count": 0, "frames_sampled": 300,
             "heap_allocs_p50": 11, "heap_allocs_p99": 60, "heap_allocs_max": 70, "heap_bytes_p99": 5000,
             "pipelines_created": 0, "validation_errors": 0}]
    v = reduce_runs(runs, STEADY_METRICS)
    assert v["p50_ms"] == 11.0 and v["p99_ms"] == 25.0 and v["pipelines_steady"] == 0, v
    assert abs(v["hitch_pct"] - 1.0) < 1e-9 and abs(v["p99_over_p50"] - 25.0 / 12.0) < 1e-9, v
    assert check(v, {"p50_ms": 15.0, "p99_ms": 25.0, "heap_allocs_p99": 60}) == []
    fails = check(v, {"p50_ms": 10.5, "p99_ms": 24.9, "pipelines_steady": 0, "missing_metric": 1})
    assert len(fails) == 3 and fails[0].startswith("p50_ms") and "not measured" in fails[2], fails
    print("perf_gate self-test: ok")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("budget", nargs="?")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--out", default=os.path.join(REPO, "build", "perf_gate"))
    ap.add_argument("--only", default="")
    ap.add_argument("--trace", action="store_true", help="write a Chrome trace of every steady run into --out")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.budget:
        ap.error("budget.json required")
    with open(a.budget, encoding="utf-8") as f:
        cfg = json.load(f)
    os.makedirs(a.out, exist_ok=True)
    if a.trace:
        cfg["trace_dir"] = os.path.abspath(a.out)
    only = {s for s in a.only.split(",") if s}
    cases = [c for c in cfg["cases"] if not only or c["name"] in only]
    raw = {c["name"]: [] for c in cases}
    try:
        for i in range(a.runs):
            for c in cases:
                r = run_case(c, cfg, a.exe, a.out, i)
                raw[c["name"]].append(r)
                s = r["steady"]
                print(f"run {i + 1} {c['name']}: p50 {s['p50_ms']:.2f} p99 {s['p99_ms']:.2f} max {s['max_ms']:.2f} ms, "
                      f"heap p99 {s.get('heap_allocs_p99', 0)} allocs, bg {r['gpu_background_pct']}%", flush=True)
    except (RuntimeError, FileNotFoundError) as e:
        print(f"ERROR: {e}")
        return 2
    summary = {"budget_file": os.path.relpath(a.budget, REPO), "runs": a.runs, "cases": {}}
    failed = False
    for c in cases:
        steady = reduce_runs([r["steady"] for r in raw[c["name"]]], STEADY_METRICS)
        fails = check(steady, c.get("budget", {}))
        entry = {"steady": steady, "steady_failures": fails,
                 "gpu_background_pct": [r["gpu_background_pct"] for r in raw[c["name"]]]}
        if c.get("first_use"):
            fu = reduce_runs([r["first_use"] for r in raw[c["name"]]], FIRST_USE_METRICS)
            entry["first_use"] = fu
            entry["first_use_failures"] = check(fu, c["first_use"].get("budget", {}))
            fails = fails + [f"first_use {x}" for x in entry["first_use_failures"]]
        summary["cases"][c["name"]] = entry
        status = "PASS" if not fails else "FAIL"
        failed = failed or bool(fails)
        print(f"{status} {c['name']}: " + ", ".join(f"{k} {v:.2f}" for k, v in steady.items()))
        for x in fails:
            print(f"    over budget: {x}")
    with open(os.path.join(a.out, "perf_gate_summary.json"), "w", encoding="utf-8") as f:
        json.dump({"summary": summary, "raw": raw}, f, indent=1)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
