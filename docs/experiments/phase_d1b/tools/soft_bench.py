# Item 204 (Phase D1-b): runtime cost of the XPBD soft tissue at 1080p. Each bench scene (1 / 8
# walkers, samples/skyline42/bench) runs in a fresh player session with the soft tissue off / on
# ("all" regions) at LOD auto and LOD full. soft_bench = every frame steps the solver with dt 1/60
# and no sleeping (render.profile_frame holds the pose with dt = 0, which would only follow the skin),
# so the numbers are the worst case. Reports frame p50/p99, the character_skin GPU ms, the
# soft embed dispatch GPU ms, the soft CPU ms and the validation errors. LOD auto: the URO keeps far
# characters on the plain skin (no soft step), LOD full forces the soft path on every walker.
#   python -P docs/experiments/phase_d1b/tools/soft_bench.py [--out docs/experiments/phase_d1b/results/soft_bench.json]
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import REPO, NEW_EXE, Session  # noqa: E402

BENCH = "samples/skyline42/bench"
SCENES = ["skyline42_bench_n1", "skyline42_bench_n8"]
MODES = [("off", "auto"), ("all", "auto"), ("off", "full"), ("all", "full")]


def run(scene, exe, soft, lod):
    os.makedirs(os.path.join(REPO, "docs", "experiments", "phase_d1b", "out"), exist_ok=True)
    s = Session(f"{BENCH}/{scene}.yun.scene.json", exe=exe,
                log=os.path.join(REPO, "docs", "experiments", "phase_d1b", "out", f"soft_{scene}_{soft}_{lod}.log"))
    try:
        s.call("render.profile_frame", frames=1, warmup_frames=0)  # creates the character state
        s.call("sim.step", steps=60)
        args = {"lod": lod}
        if soft != "off":
            args.update(soft_tissue=soft, soft_bench=True)
        s.call("character.drive", **args)
        prof = s.call("render.profile_frame", frames=300, warmup_frames=120)
        status = s.call("character.status")
    finally:
        s.close()
    passes = {}
    for p in prof.get("passes", []):
        n = p.get("pass_name", "")
        passes[n] = round(passes.get(n, 0.0) + p.get("gpu_time_ms", 0.0), 4)
    regions = [r for c in status.get("list", []) for r in c.get("soft", [])]
    return {"scene": scene, "soft": soft, "lod": lod, "p50_ms": prof["p50_ms"], "p99_ms": prof["p99_ms"],
            "gpu_ms": prof["total_gpu_ms"], "cpu_ms": prof["total_cpu_ms"], "validation_errors": prof["validation_errors"],
            "skinning_gpu_ms": passes.get("character_skin", 0.0), "soft_embed_gpu_ms": passes.get("character_soft_embed", 0.0),
            "characters": status.get("characters", 0), "soft_ms": status.get("soft_ms", 0.0),
            "soft_dispatches": status.get("soft_dispatches", 0), "soft_vertices": status.get("soft_vertices", 0),
            "soft_regions_stepped": len(regions), "soft_explosions": sum(r.get("explosions", 0) for r in regions),
            "max_offset_m": max([r.get("max_offset_m", 0.0) for r in regions] or [0.0]),
            "load_ms": status.get("load_ms", 0.0), "animate_ms": status.get("animate_ms", 0.0)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=NEW_EXE)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    rows = []
    for scene in SCENES:
        for soft, lod in MODES:
            r = run(scene, a.exe, soft, lod)
            print(json.dumps(r), flush=True)
            rows.append(r)
    if a.out:
        with open(os.path.join(REPO, a.out), "w", encoding="utf-8") as f:
            json.dump(rows, f, indent=1)


if __name__ == "__main__":
    main()
