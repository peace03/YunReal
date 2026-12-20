# Item 202: character cost benches at 1080p. Each bench scene (samples/skyline42/bench) is loaded in a
# fresh player session (optionally --rt-gi), stepped 60 fixed steps so the walkers move, then
# render.profile_frame (300 frames after 120 warm-up) and character.status. Reports frame p50/p99, the
# GPU ms of the character_skinning pass and of the passes that read the skinned / VAT geometry, and the
# CPU ms of path + animation + palettes. --rt-mode compares refit / rebuild for the BLAS update.
#   python -P docs/experiments/phase_d1a/tools/char_bench.py [--rt] [--rt-mode refit|rebuild] [--out results/x.json]
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_session import REPO, NEW_EXE, Session  # noqa: E402

BENCH = "samples/skyline42/bench"
SCENES = ["skyline42_vat0", "skyline42_bench_n1", "skyline42_bench_n8", "skyline42_bench_n32", "skyline42_vat200"]


def run(scene, exe, rt, rt_mode, lod):
    flags = ["--rt-gi"] if rt else []
    s = Session(f"{BENCH}/{scene}.yun.scene.json", exe=exe, flags=flags,
                log=os.path.join(REPO, "docs", "experiments", "phase_d1a", "out", f"bench_{scene}.log"))
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)  # creates the character state
        s.call("sim.step", steps=60)  # walkers move (the profile then holds their gait, dt = 0)
        if rt_mode or lod:
            try:
                args = {}
                if rt_mode:
                    args["rt_mode"] = rt_mode
                if lod:
                    args["lod"] = lod
                s.call("character.drive", **args)
            except RuntimeError:
                pass  # no SkinnedCharacter in the scene
        prof = s.call("render.profile_frame", frames=300, warmup_frames=120)
        status = s.call("character.status")
    finally:
        s.close()
    passes = {}
    for p in prof.get("passes", []):  # every GPU timer, summed by name (csm cascades etc.)
        n = p.get("pass_name", "")
        passes[n] = round(passes.get(n, 0.0) + p.get("gpu_time_ms", 0.0), 4)
    return {"scene": scene, "rt": rt, "rt_mode": rt_mode or "refit", "lod": lod or "auto",
            "p50_ms": prof["p50_ms"], "p99_ms": prof["p99_ms"], "gpu_ms": prof["total_gpu_ms"],
            "cpu_ms": prof["total_cpu_ms"], "validation_errors": prof["validation_errors"], "passes": passes,
            "characters": status.get("characters", 0), "vat_instances": status.get("vat_instances", 0),
            "skinned_vertices": status.get("vertices_this_frame", 0), "animate_ms": status.get("animate_ms", 0.0),
            "load_ms": status.get("load_ms", 0.0), "lod_triangles": status.get("lod_triangles"), "vat_bake_ms": status.get("vat_bake_ms", 0.0)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=NEW_EXE)
    ap.add_argument("--rt", action="store_true")
    ap.add_argument("--rt-mode", default="")
    ap.add_argument("--lod", default="")
    ap.add_argument("--only", default="")
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    os.makedirs(os.path.join(REPO, "docs", "experiments", "phase_d1a", "out"), exist_ok=True)
    rows = []
    for scene in SCENES:
        if a.only and scene not in a.only.split(","):
            continue
        r = run(scene, a.exe, a.rt, a.rt_mode, a.lod)
        print(json.dumps(r), flush=True)
        rows.append(r)
    if a.out:
        with open(os.path.join(REPO, a.out), "w", encoding="utf-8") as f:
            json.dump(rows, f, indent=1)


if __name__ == "__main__":
    main()
