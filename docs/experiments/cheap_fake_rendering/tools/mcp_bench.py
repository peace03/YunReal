# A/B frame-cost driver for `yunreal_player --mcp` (measurement only: it renders nothing itself).
#   python -P mcp_bench.py <config.json> [--runs 3] [--out <dir>]
# config.json: {"frames": 300, "pass_samples": 7, "width": 1920, "height": 1080,
#               "variants": [{"name": "A", "scene": "...", "exe": "...", "cwd": "...", "camera": "",
#                             "steps": [{"tool": "scene.patch", "args": {...}}]}]}
# Each run starts every variant in turn (A B A B ...), records the background GPU load (nvidia-smi)
# right before, runs the pre-steps, one render.profile_frame of `frames` frames (p50/p95) and
# `pass_samples` single-frame profiles (per-pass GPU ms, median). Paths are relative to the repo.
import argparse
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
DEFAULT_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")


def gpu_load():
    time.sleep(4)  # let the previous player exit and the clocks settle: sample the background only
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu,memory.used", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=20).stdout.strip()
        apps = subprocess.run(["nvidia-smi", "--query-compute-apps=process_name", "--format=csv,noheader"],
                              capture_output=True, text=True, timeout=20).stdout.strip().splitlines()
        return {"util_mem": out, "apps": [os.path.basename(a.strip()) for a in apps if a.strip()]}
    except Exception as e:  # noqa: BLE001 - measurement metadata only
        return {"error": str(e)}


def run_variant(v, cfg, log_path):
    exe = os.path.join(REPO, v.get("exe") or DEFAULT_EXE)
    cwd = os.path.join(REPO, v.get("cwd") or ".")
    scene = os.path.join(REPO, v["scene"])
    cmd = [exe, "--mcp", "--scene", scene, "--width", str(cfg.get("width", 1920)), "--height", str(cfg.get("height", 1080))]
    if not cfg.get("validation", False):
        cmd.append("--no-validation")
    log = open(log_path, "a", encoding="utf-8", errors="replace")
    p = subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True,
                         encoding="utf-8", bufsize=1)
    ids = iter(range(1, 1 << 30))

    def call(tool, args):
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": next(ids), "method": "tools/call",
                                  "params": {"name": tool, "arguments": args}}) + "\n")
        p.stdin.flush()
        line = p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited during {tool} (see {log_path})")
        r = json.loads(line)
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if not res or res.get("isError"):
            raise RuntimeError(f"{tool} failed: {text or r.get('error')}")
        return text

    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}}) + "\n")
    p.stdin.flush()
    p.stdout.readline()
    try:
        call("scene.load", {"scene_path": scene})
        for st in v.get("steps", []):
            call(st["tool"], st.get("args", {}))
        cam = {"camera_entity": v["camera"]} if v.get("camera") else {}
        long = json.loads(call("render.profile_frame", {"frames": cfg.get("frames", 300), **cam}))
        samples = [json.loads(call("render.profile_frame", {"frames": 1, **cam})) for _ in range(cfg.get("pass_samples", 7))]
    finally:
        p.stdin.close()
        p.wait(timeout=120)
        log.close()
    passes = {}
    draws = {}
    tris = {}
    for s in samples:
        ms, dc, tc = {}, {}, {}
        for ps in s.get("passes", []):  # same-named passes (bloom mips) are summed per frame
            ms[ps["pass_name"]] = ms.get(ps["pass_name"], 0.0) + ps["gpu_time_ms"]
            dc[ps["pass_name"]] = dc.get(ps["pass_name"], 0) + ps.get("draw_calls", 0)
            tc[ps["pass_name"]] = tc.get(ps["pass_name"], 0) + ps.get("triangles", 0)
        for k in ms:
            passes.setdefault(k, []).append(ms[k])
            draws.setdefault(k, []).append(dc[k])
            tris.setdefault(k, []).append(tc[k])
    return {
        "p50_ms": long.get("p50_ms"), "p95_ms": long.get("p95_ms"),
        "gpu_ms": statistics.median([s.get("total_gpu_ms", 0.0) for s in samples]),
        "passes": {k: statistics.median(x) for k, x in passes.items()},
        "draw_calls": {k: statistics.median(x) for k, x in draws.items()},
        "triangles": {k: statistics.median(x) for k, x in tris.items()},
        "validation_errors": long.get("validation_errors"), "foliage": long.get("foliage"),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("config")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    with open(a.config, encoding="utf-8-sig") as f:
        cfg = json.load(f)
    out_dir = a.out or os.path.join(os.path.dirname(os.path.abspath(a.config)), "..", "out")
    os.makedirs(out_dir, exist_ok=True)
    stem = os.path.splitext(os.path.basename(a.config))[0]
    log_path = os.path.join(out_dir, stem + "_stderr.log")
    runs = []
    for r in range(a.runs):
        for v in cfg["variants"]:
            bg = gpu_load()
            t0 = time.time()
            res = run_variant(v, cfg, log_path)
            res.update({"variant": v["name"], "run": r + 1, "background_gpu": bg, "seconds": round(time.time() - t0, 1)})
            runs.append(res)
            print(f"run {r + 1} {v['name']}: p50 {res['p50_ms']:.2f} ms, gpu {res['gpu_ms']:.2f} ms, bg {bg}", flush=True)
    summary = {}
    for v in cfg["variants"]:
        rs = [x for x in runs if x["variant"] == v["name"]]
        names = sorted({k for x in rs for k in x["passes"]})
        summary[v["name"]] = {
            "p50_ms": statistics.median(x["p50_ms"] for x in rs),
            "p95_ms": statistics.median(x["p95_ms"] for x in rs),
            "gpu_ms": statistics.median(x["gpu_ms"] for x in rs),
            "passes": {k: statistics.median(x["passes"].get(k, 0.0) for x in rs) for k in names},
            "draw_calls": {k: statistics.median(x["draw_calls"].get(k, 0) for x in rs) for k in names},
            "triangles": {k: statistics.median(x.get("triangles", {}).get(k, 0) for x in rs) for k in names},
        }
    with open(os.path.join(out_dir, stem + ".bench.json"), "w", encoding="utf-8") as f:
        json.dump({"config": cfg, "runs": runs, "summary": summary}, f, indent=1)
    for name, s in summary.items():
        print(f"== {name}: p50 {s['p50_ms']:.3f} p95 {s['p95_ms']:.3f} gpu {s['gpu_ms']:.3f}")
        for k, ms in sorted(s["passes"].items(), key=lambda kv: -kv[1]):
            if ms >= 0.005:
                print(f"   {k:40s} {ms:8.3f} ms  draws {s['draw_calls'][k]}  tris {s['triangles'][k]:.0f}")


if __name__ == "__main__":
    sys.exit(main())
