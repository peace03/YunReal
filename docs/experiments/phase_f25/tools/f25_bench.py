"""Item 225 cost and validation: skyline42_f2a_face at 1080p, validation layer on, one session per
mode (off / facial / facial + soft / soft only), 240 frames each after 120 warmup frames.

    python -P docs/experiments/phase_f25/tools/f25_bench.py [--clip out/lipsync/l1_neutral.v30.yfacial.json]
"""

import argparse
import json
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
from mcp_session import REPO, Session  # noqa: E402

F25 = os.path.join(REPO, "docs", "experiments", "phase_f25")
MODES = {"off": (False, ""), "facial": (True, ""), "facial_soft": (True, "face"), "soft": (False, "face")}


def run(mode, clip):
    facial, soft = MODES[mode]
    s = Session("samples/skyline42/skyline42_f2a_face.yun.scene.json", log=os.path.join(F25, "out", f"bench_{mode}.log"))
    try:
        s.call("character.drive", lod="full", soft_tissue=soft)
        s.call("render.profile_frame", frames=1, warmup_frames=0)
        if facial:
            s.call("facial.play", clip=clip, layer="speech", loop=True)
            s.call("facial.set", weights={"eyeBlinkLeft": 0.8, "eyeBlinkRight": 0.8})
        s.call("render.profile_frame", frames=1, warmup_frames=120)
        gpu, cpu = [], {"facial_ms": [], "soft_ms": []}
        for _ in range(60):  # the simulation advances, so every measured frame skins and morphs
            s.call("sim.step", steps=1)
            r = s.call("render.profile_frame", frames=1, warmup_frames=0)
            gpu.append({p["pass_name"]: p["gpu_time_ms"] for p in r["passes"]} | {"total": r["total_gpu_ms"]})
            if facial:
                cpu["facial_ms"].append(s.call("facial.status")["facial_ms"])
            if soft:
                cpu["soft_ms"].append(s.call("character.status")["soft_ms"])
        keep = [k for k in gpu[0] if k == "total" or "skin" in k or "gbuffer" in k or "cascade" in k]
        return {"gpu_ms_p50": {k: round(statistics.median(g.get(k, 0.0) for g in gpu), 4) for k in keep},
                "cpu_ms_p50": {k: round(statistics.median(v), 4) for k, v in cpu.items() if v},
                "validation_errors": r["validation_errors"], "validation_layer_active": r["validation_layer_active"]}
    finally:
        s.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clip", default=os.path.join(F25, "out", "lipsync", "l1_neutral.v30.yfacial.json"))
    a = ap.parse_args()
    res = {m: run(m, a.clip) for m in MODES}
    with open(os.path.join(F25, "results", "bench.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(res, f, indent=1)
    print(json.dumps(res, indent=1))


if __name__ == "__main__":
    main()
