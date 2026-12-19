# Item 181: quiet-machine 1080p p50 of path D d12 under each weather (fresh `yunreal_player --mcp`
# per run, validation off). Variants alternate inside every round: base (origin/main) clear, new
# clear, new rain / fog / wind / storm (weather.set transition_s 0 right after scene.load). 600
# frames are rendered and discarded (laptop GPU clock ramp), then 300 measured; the weather and
# cloud passes are read from the same report.
#   python -P docs/experiments/phase_b3/tools/weather_perf.py --base <exe> --out <json> [--runs 3]
import argparse
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "docs", "experiments", "phase_b2", "tools"))
from p50_quiet import machine_state  # noqa: E402

NEW_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
SCENE = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_d", "forest_cabin_d12.yun.scene.json")
VARIANTS = [("base_clear", "base", None), ("new_clear", "new", None), ("new_rain", "new", "rain"),
            ("new_fog", "new", "fog"), ("new_wind", "new", "wind"), ("new_storm", "new", "storm")]
PASS_KEYS = ("weather_particles_simulate", "weather_particles_draw", "cloud", "volumetric_fog", "foliage", "water")


def run_once(exe, weather, camera, log):
    cmd = [exe, "--mcp", "--no-validation", "--scene", SCENE, "--width", "1920", "--height", "1080"]
    with open(log, "a", encoding="utf-8", errors="replace") as lf:
        p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=lf, text=True,
                             encoding="utf-8", bufsize=1)
        ids = iter(range(1, 1 << 30))

        def call(tool, args):
            p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": next(ids), "method": "tools/call",
                                      "params": {"name": tool, "arguments": args}}) + "\n")
            p.stdin.flush()
            r = json.loads(p.stdout.readline())
            res = r.get("result") or {}
            text = (res.get("content") or [{}])[0].get("text", "")
            if not res or res.get("isError"):
                raise RuntimeError(f"{tool}: {text or r.get('error')}")
            return text

        try:
            p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}}) + "\n")
            p.stdin.flush()
            p.stdout.readline()
            call("scene.load", {"scene_path": SCENE})
            if weather:
                call("weather.set", {"state": weather, "transition_s": 0})
            cam = {"camera_entity": camera} if camera else {}
            call("render.profile_frame", {"frames": 600, **cam})  # GPU clock ramp, discarded
            rep = json.loads(call("render.profile_frame", {"frames": 300, **cam}))
            wx = json.loads(call("weather.get", {})) if weather else {}
        finally:
            p.stdin.close()
            p.wait(timeout=180)
    out = {k: rep[k] for k in ("p50_ms", "p95_ms", "p99_ms", "max_ms", "hitch_count", "total_gpu_ms",
                               "heap_allocs_p50", "pipelines_created") if k in rep}
    out["passes_ms"] = {ps["pass_name"]: round(ps["gpu_time_ms"], 4) for ps in rep.get("passes", [])
                        if any(k in ps["pass_name"] for k in PASS_KEYS)}
    if wx:
        out["particles"] = {k: wx.get(k) for k in ("rain_particles", "mote_particles", "leaf_particles")}
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--base", required=True)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--camera", default="")
    a = ap.parse_args()
    exes = {"new": NEW_EXE, "base": os.path.abspath(a.base)}
    log_dir = os.path.join(os.path.dirname(HERE), "out")  # player stderr stays out of results/ (git-ignored)
    os.makedirs(log_dir, exist_ok=True)
    log = os.path.join(log_dir, os.path.splitext(os.path.basename(a.out))[0] + ".log")
    result = {"started": time.strftime("%Y-%m-%d %H:%M:%S"), "scene": SCENE, "camera": a.camera or "player",
              "runs": a.runs, "variants": {v[0]: [] for v in VARIANTS}}
    for i in range(a.runs):
        for name, exe_tag, weather in VARIANTS:
            time.sleep(3)
            state = machine_state()
            rep = run_once(exes[exe_tag], weather, a.camera, log)
            rep["machine"] = state
            result["variants"][name].append(rep)
            print(f"r{i + 1} {name}: p50 {rep['p50_ms']:.2f} p99 {rep.get('p99_ms', 0):.2f} max {rep['max_ms']:.2f} "
                  f"hitch {rep.get('hitch_count')} passes {rep['passes_ms']} gpu_bg {state.get('gpu_util_pct')}%",
                  flush=True)
            with open(a.out, "w", encoding="utf-8") as f:
                json.dump(result, f, indent=1)
    result["median"] = {name: {k: statistics.median(r[k] for r in runs) for k in ("p50_ms", "p99_ms", "max_ms")}
                        for name, runs in result["variants"].items()}
    result["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1)
    for name, m in result["median"].items():
        print(f"median {name}: p50 {m['p50_ms']:.2f} p99 {m['p99_ms']:.2f} max {m['max_ms']:.2f}")


if __name__ == "__main__":
    main()
