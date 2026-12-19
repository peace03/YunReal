# Item 181: which WindSettings parameter drives path D foliage G-Buffer cost. One session, each
# variant set by scene.patch on the scene's WindSettings, 300 warm-up + N measured frames (default 300, max 600).
#   python -P docs/experiments/phase_b3/tools/wind_probe.py <player.exe> <out.json> [--frames N] [variant ...]
# Repeated variant names are measured again (keys get a #n suffix).
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
SCENE = os.path.join(REPO, "docs", "experiments", "prompt_to_scene", "scene_d", "forest_cabin_d12.yun.scene.json")
AUTHORED = {"strength": 0.6, "gust_strength": 0.6, "scroll_speed": 3.0}
VARIANTS = {
    "authored": {}, "strength_1.5": {"strength": 1.5}, "strength_0.1": {"strength": 0.1},
    "scroll_7.5": {"scroll_speed": 7.5}, "gust_0.75": {"gust_strength": 0.75},
    "storm_like": {"strength": 1.56, "gust_strength": 0.75, "scroll_speed": 7.5}, "authored_again": {},
    # weather.set storm on this scene with the first (4x) and the shipped (2.5x) wind formula.
    "storm_4x": {"strength": 2.64, "gust_strength": 0.86, "scroll_speed": 6.8},
    "storm_2_5x": {"strength": 1.52, "gust_strength": 0.73, "scroll_speed": 6.8},
    "s1.52_only": {"strength": 1.52},
    "s1.52_scroll6.8": {"strength": 1.52, "scroll_speed": 6.8},
    "s1.1_g0.7_scroll6.8": {"strength": 1.1, "gust_strength": 0.7, "scroll_speed": 6.8},
}


def main():
    exe, out = sys.argv[1], sys.argv[2]
    rest = sys.argv[3:]
    frames = 300
    if rest[:1] == ["--frames"]:
        frames, rest = int(rest[1]), rest[2:]
    names = rest or list(VARIANTS)
    scene = json.load(open(SCENE, encoding="utf-8"))
    idx = next(i for i, e in enumerate(scene["entities"]) if "WindSettings" in e.get("components", {}))
    p = subprocess.Popen([exe, "--mcp", "--no-validation", "--scene", SCENE, "--width", "1920", "--height", "1080"],
                         cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                         text=True, encoding="utf-8", bufsize=1)
    ids = iter(range(1, 1 << 30))

    def call(tool, args):
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": next(ids), "method": "tools/call",
                                  "params": {"name": tool, "arguments": args}}) + "\n")
        p.stdin.flush()
        res = json.loads(p.stdout.readline()).get("result") or {}
        if res.get("isError", True):
            raise RuntimeError(f"{tool} failed")
        return res["content"][0]["text"]

    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}}) + "\n")
    p.stdin.flush()
    p.stdout.readline()
    result = {}
    for n, name in enumerate(names):
        vals = {**AUTHORED, **VARIANTS[name]}
        call("scene.patch", {"patch": [{"op": "replace", "path": f"/entities/{idx}/components/WindSettings/{k}",
                                        "value": v} for k, v in vals.items()]})
        rep = json.loads(call("render.profile_frame", {"frames": frames, "warmup_frames": 300}))
        passes = {x["pass_name"]: round(x["gpu_time_ms"], 3) for x in rep["passes"] if x["pass_name"].startswith("foliage")}
        result[f"{name}#{n}"] = {"wind": vals, "p50_ms": rep["p50_ms"], "total_gpu_ms": round(rep["total_gpu_ms"], 3),
                        "foliage": passes}
        print(name, rep["p50_ms"], passes.get("foliage_gbuffer"), passes.get("foliage_gbuffer_late"), flush=True)
    p.stdin.close()
    p.wait(timeout=120)
    json.dump(result, open(out, "w", encoding="utf-8"), indent=1)


if __name__ == "__main__":
    main()
