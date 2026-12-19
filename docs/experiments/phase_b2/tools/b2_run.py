# Phase B2 stutter probe: one `yunreal_player --mcp` session per run, timing startup, scene.load and
# the first frames after the load (warmup 0, per-frame samples), then a steady 300-frame profile.
#   python -P b2_run.py --scene <scene> --out <result.json> [--exe <player>] [--cwd <checkout>]
#       [--first 120] [--frames 300] [--camera <entity>] [--env KEY=VALUE ...] [--trace <path>]
#       [--steps <steps.json>] [--validation]
# Run under scripts/vulkan_env.ps1 (Vulkan SDK on PATH). Paths are relative to this checkout.
import argparse
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
DEFAULT_EXE = os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
DROP = ("passes", "foliage", "grass", "mesh_lod_instances")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scene", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--cwd", default=REPO)
    ap.add_argument("--first", type=int, default=120)
    ap.add_argument("--frames", type=int, default=300)
    ap.add_argument("--camera", default="")
    ap.add_argument("--env", action="append", default=[])
    ap.add_argument("--trace", default="")
    ap.add_argument("--steps", default="")
    ap.add_argument("--validation", action="store_true")
    ap.add_argument("--prewarm", action="store_true", help="scene.prewarm after the load (and steps)")
    ap.add_argument("--prewarm-frames", type=int, default=2, help="scene.prewarm frames (0 = model preload only)")
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    a = ap.parse_args()
    env = dict(os.environ)
    for kv in a.env:
        k, _, v = kv.partition("=")
        env[k] = v
    scene = os.path.abspath(os.path.join(REPO, a.scene))
    cmd = [os.path.abspath(a.exe), "--mcp", "--width", str(a.width), "--height", str(a.height)]
    if not a.validation:
        cmd.append("--no-validation")
    os.makedirs(os.path.dirname(os.path.abspath(a.out)) or ".", exist_ok=True)
    log = open(a.out + ".log", "w", encoding="utf-8", errors="replace")
    t0 = time.perf_counter()
    p = subprocess.Popen(cmd, cwd=os.path.abspath(a.cwd), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log,
                         text=True, encoding="utf-8", bufsize=1, env=env)
    ids = iter(range(1, 1 << 30))

    def rpc(method, params):
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": next(ids), "method": method, "params": params}) + "\n")
        p.stdin.flush()
        line = p.stdout.readline()
        if not line:
            raise RuntimeError(f"player exited during {method} (see {a.out}.log)")
        return json.loads(line)

    def call(tool, args):
        t = time.perf_counter()
        r = rpc("tools/call", {"name": tool, "arguments": args})
        res = r.get("result") or {}
        text = (res.get("content") or [{}])[0].get("text", "")
        if not res or res.get("isError"):
            raise RuntimeError(f"{tool} failed: {text or r.get('error')}")
        return text, time.perf_counter() - t

    out = {"scene": a.scene, "exe": os.path.relpath(os.path.abspath(a.exe), REPO), "env": a.env}
    try:
        rpc("initialize", {})
        out["startup_s"] = time.perf_counter() - t0
        _, out["scene_load_s"] = call("scene.load", {"scene_path": scene})
        if a.steps:
            with open(a.steps, encoding="utf-8") as f:
                for st in json.load(f):
                    call(st["tool"], st.get("args", {}))
        if a.prewarm:
            text, out["prewarm_s"] = call("scene.prewarm", {"frames": a.prewarm_frames})
            out["prewarm"] = json.loads(text)
        cam = {"camera_entity": a.camera} if a.camera else {}
        if a.first > 0:
            text, secs = call("render.profile_frame", {"frames": a.first, "warmup_frames": 0, "include_samples": True,
                                                       **({"trace_path": os.path.abspath(a.trace)} if a.trace else {}),
                                                       **cam})
            out["first_use"] = {k: v for k, v in json.loads(text).items() if k not in DROP}
            out["first_use"]["call_s"] = secs
        if a.frames > 0:
            text, _ = call("render.profile_frame", {"frames": a.frames, "include_samples": True, **cam})
            out["steady"] = {k: v for k, v in json.loads(text).items() if k not in DROP}
    finally:
        p.stdin.close()
        p.wait(timeout=180)
        log.close()
    out["total_s"] = time.perf_counter() - t0
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1)
    fu, st = out.get("first_use", {}), out.get("steady", {})
    print(f"{os.path.basename(a.out)}: startup {out['startup_s']:.2f}s load {out['scene_load_s']:.2f}s "
          f"prewarm {out.get('prewarm_s', 0):.2f}s | first "
          f"max {fu.get('max_ms', 0):.1f} p99 {fu.get('p99_ms', 0):.1f} pso {fu.get('pipelines_created', 0)}"
          f"/{fu.get('pipeline_create_ms', 0):.1f}ms | steady p50 {st.get('p50_ms', 0):.2f} p99 {st.get('p99_ms', 0):.2f}"
          f" heap p50 {st.get('heap_allocs_p50', 0)} | pso total {st.get('pipelines_created_total', 0)}"
          f"/{st.get('pipeline_create_total_ms', 0):.0f}ms cache {st.get('pipeline_cache_loaded_bytes', 0)}B")
    return 0


if __name__ == "__main__":
    sys.exit(main())
