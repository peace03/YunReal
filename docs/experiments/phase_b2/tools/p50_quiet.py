# Item 180 (4): quiet-machine 1080p p50 remeasurement of path D and the three MS1 scenes.
# Every run is a fresh `yunreal_player --mcp` (validation off); the new and the base (origin/main)
# player alternate per case. After scene.load, 600 frames are rendered and discarded (laptop GPU
# clock ramp: ~330 frames after a CPU-bound load), then 300 frames are measured. The machine state
# (GPU utilization, top CPU processes) is sampled before every run.
#   python -P docs/experiments/phase_b2/tools/p50_quiet.py --out <json> [--runs 3] [--base <exe>]
import argparse
import json
import os
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
NEW_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
PD = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json"
S3 = "docs/experiments/prompt_to_scene/stage3/{0}/{0}.yun.scene.json"
CASES = [
    ("pathd_d12_player", PD, ""),
    ("pathd_d12_review_cam", PD, "review_cam"),
    ("ms1_coast_player", S3.format("coast"), ""),
    ("ms1_canyon_player", S3.format("canyon"), ""),
    ("ms1_meadow_player", S3.format("meadow"), ""),
    ("ms1_coast_review_cam", S3.format("coast"), "review_cam"),
    ("ms1_canyon_review_cam", S3.format("canyon"), "review_cam"),
    ("ms1_meadow_review_cam", S3.format("meadow"), "review_cam"),
]


def machine_state():
    state = {}
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu,clocks.gr,temperature.gpu,power.draw",
                              "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=20).stdout
        u, clk, temp, pw = [x.strip() for x in out.splitlines()[0].split(",")]
        state.update(gpu_util_pct=int(float(u)), gpu_clock_mhz=int(float(clk)), gpu_temp_c=float(temp), gpu_power_w=pw)
    except Exception as e:  # noqa: BLE001 - metadata only
        state["gpu_error"] = str(e)
    ps = ("Get-Counter '\\Process(*)\\% Processor Time' -ErrorAction SilentlyContinue | "
          "Select-Object -ExpandProperty CounterSamples | Where-Object { $_.InstanceName -notin @('_total','idle') } | "
          "Sort-Object CookedValue -Descending | Select-Object -First 5 | "
          "ForEach-Object { '{0}={1:N0}' -f $_.InstanceName, $_.CookedValue }")
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True, timeout=60)
        state["top_cpu_pct"] = [x.strip() for x in out.stdout.splitlines() if x.strip()]
    except Exception as e:  # noqa: BLE001
        state["cpu_error"] = str(e)
    return state


def run_once(exe, scene, camera, log):
    cmd = [exe, "--mcp", "--no-validation", "--scene", os.path.join(REPO, scene), "--width", "1920", "--height", "1080"]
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
            call("scene.load", {"scene_path": os.path.join(REPO, scene)})
            cam = {"camera_entity": camera} if camera else {}
            call("render.profile_frame", {"frames": 600, **cam})  # GPU clock ramp, discarded
            rep = json.loads(call("render.profile_frame", {"frames": 300, **cam}))
        finally:
            p.stdin.close()
            p.wait(timeout=180)
    keys = ("p50_ms", "p95_ms", "p99_ms", "max_ms", "hitch_count", "total_gpu_ms", "validation_errors",
            "heap_allocs_p50")
    return {k: rep[k] for k in keys if k in rep}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--base", default=os.path.join(REPO, "..", "loach-base", "build", "windows-msvc-release", "apps",
                                                   "yunreal_player", "yunreal_player.exe"))
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    exes = {"new": NEW_EXE}
    if a.base and os.path.isfile(a.base):
        exes["base"] = os.path.abspath(a.base)
    only = {s for s in a.only.split(",") if s}
    log = os.path.splitext(a.out)[0] + ".log"
    result = {"started": time.strftime("%Y-%m-%d %H:%M:%S"), "exes": exes, "runs": a.runs, "cases": {}}
    for name, scene, camera in CASES:
        if only and name not in only:
            continue
        entry = {"scene": scene, "camera": camera or "player (scene default)", "runs": {k: [] for k in exes}}
        for i in range(a.runs):
            for tag, exe in exes.items():
                time.sleep(3)
                state = machine_state()
                t0 = time.time()
                rep = run_once(exe, scene, camera, log)
                rep.update(machine=state, session_s=round(time.time() - t0, 1))
                entry["runs"][tag].append(rep)
                print(f"{name} {tag} r{i + 1}: p50 {rep['p50_ms']:.2f} p95 {rep['p95_ms']:.2f} max {rep['max_ms']:.2f} "
                      f"gpu_bg {state.get('gpu_util_pct')}%", flush=True)
        entry["median"] = {tag: {k: statistics.median(r[k] for r in runs)
                                 for k in ("p50_ms", "p95_ms", "max_ms") if all(k in r for r in runs)}
                           for tag, runs in entry["runs"].items()}
        result["cases"][name] = entry
        with open(a.out, "w", encoding="utf-8") as f:
            json.dump(result, f, indent=1)
    result["finished"] = time.strftime("%Y-%m-%d %H:%M:%S")
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
