# Item 194 (Phase C1): main-thread cost of the collision impact audio dispatch (release player).
#   python -P docs/experiments/phase_c1/tools/impact_audio_cost.py [--exe <player>] [--loads 8]
# Each scene.load drops the Upsilon props onto the floor (settling hits -> proc:impact one-shots).
# sim.step 1 per call, interact.status after each: impact_audio_ms is that call's dispatch time
# (impulse filter + token bucket + play_clip), interact_ms the interaction glue. The first load is
# cold (first voices, first allocations); later loads are warm.
import argparse
import json
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "scripts"))
from perf_gate import Player  # noqa: E402

SCENE = os.path.join(REPO, "samples", "upsilon", "upsilon_core.yun.scene.json")
RESULTS = os.path.join(REPO, "docs", "experiments", "phase_c1", "results")

ap = argparse.ArgumentParser()
ap.add_argument("--exe", default=os.path.join(REPO, "build", "windows-msvc-release", "apps", "yunreal_player",
                                              "yunreal_player.exe"))
ap.add_argument("--loads", type=int, default=8)
ap.add_argument("--frames", type=int, default=120)
a = ap.parse_args()
log_dir = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c1_perf")
os.makedirs(log_dir, exist_ok=True)
pl = Player(a.exe, REPO, SCENE, 1280, 720, True, os.path.join(log_dir, "impact_audio_stderr.log"))
loads = []
try:
    for li in range(a.loads):
        pl.call("scene.load", {"scene_path": SCENE})
        hit, quiet, inter = [], [], []
        s0 = json.loads(pl.call("interact.status", {}))
        prev = s0["impacts_played"] + s0["impacts_limited"]
        for _ in range(a.frames):
            pl.call("sim.step", {"steps": 1})
            s = json.loads(pl.call("interact.status", {}))
            played = s["impacts_played"] + s["impacts_limited"]
            (hit if played > prev else quiet).append(s["impact_audio_ms"])
            inter.append(s["interact_ms"])
            prev = played
        loads.append({"load": li, "load_call_impact_ms": s0["impact_audio_ms"], "impacts_played": s["impacts_played"], "impacts_limited": s["impacts_limited"],
                      "hit_frames": len(hit), "hit_ms_max": max(hit, default=0.0),
                      "hit_ms_mean": statistics.fmean(hit) if hit else 0.0,
                      "quiet_ms_max": max(quiet, default=0.0), "interact_ms_p50": statistics.median(inter),
                      "interact_ms_max": max(inter)})
        print(loads[-1])
    # Pile-up: 12 crates added by scene.patch, dropped together from 1.5 m in the corridor (the per-step
    # voice cap and the token bucket bound the dispatch).
    pile = {"frames": [], "max_ms": 0.0}
    pl.call("scene.load", {"scene_path": SCENE})
    s0 = json.loads(pl.call("interact.status", {}))
    crates = [{"id": f"PileCrate{i}", "components": {
        "Transform": {"position": [-1.2 + 0.6 * (i % 4), 1.5 + 0.6 * (i // 4), -6.0], "rotation_euler_deg": [0, 15 * i, 0]},
        "RigidBody": {"motion_type": "dynamic", "mass": 6.0, "linear_damping": 0.1, "angular_damping": 0.2},
        "Collider": {"shape": "box", "half_extents": [0.25, 0.25, 0.25], "friction": 0.6, "restitution": 0.1},
        "Interactable": {"kind": "prop"}}} for i in range(12)]
    pl.call("scene.patch", {"patch": [{"op": "add", "path": "/entities/-", "value": c} for c in crates]})
    prev = (s0["impacts_played"], s0["impacts_limited"])
    for _ in range(a.frames):
        pl.call("sim.step", {"steps": 1})
        s = json.loads(pl.call("interact.status", {}))
        cur = (s["impacts_played"], s["impacts_limited"])
        if cur != prev:
            pile["frames"].append({"played": cur[0] - prev[0], "limited": cur[1] - prev[1], "ms": s["impact_audio_ms"]})
        pile["max_ms"] = max(pile["max_ms"], s["impact_audio_ms"])
        prev = cur
    pile["played"] = sum(f["played"] for f in pile["frames"])
    pile["limited"] = sum(f["limited"] for f in pile["frames"])
    print({k: v for k, v in pile.items() if k != "frames"})
finally:
    pl.close()
warm = loads[1:]
summary = {"scene": "samples/upsilon/upsilon_core.yun.scene.json", "frames_per_load": a.frames,
           "warm_hit_ms_max": max(l["hit_ms_max"] for l in warm),
           "warm_quiet_ms_max": max(l["quiet_ms_max"] for l in warm),
           "warm_interact_ms_p50": statistics.median(l["interact_ms_p50"] for l in warm),
           "cold_hit_ms_max": loads[0]["hit_ms_max"], "pileup_12_crates": pile, "loads": loads}
print({k: v for k, v in summary.items() if k not in ("loads", "pileup_12_crates")})
with open(os.path.join(RESULTS, "impact_audio_cost.json"), "w", encoding="utf-8") as f:
    json.dump(summary, f, indent=1)
