#!/usr/bin/env python3
"""F2-b: brief -> slice robustness batch (item 222). Each sample brief x several layout seeds, no seeded
defect: how often the first gate passes, whether the loop fixes the rest, seconds per slice.
Slices go to build/f2b_batch/ (not committed); the summary to results/slice_batch.json.

  python -P docs/experiments/phase_f2b/tools/f2b_slice_batch.py [--seeds 1 2 3 4 5]
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import os
import re
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
_s = importlib.util.spec_from_file_location("brief_to_slice", os.path.join(REPO, "scripts", "brief_to_slice.py"))
bts = importlib.util.module_from_spec(_s)
_s.loader.exec_module(bts)

BRIEFS = ["sub_engine_room", "fog_lighthouse", "desert_ruins"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", type=int, nargs="+", default=[1, 2, 3, 4, 5])
    a = ap.parse_args()
    root = os.path.join(REPO, "build", "f2b_batch")
    os.makedirs(os.path.join(root, "briefs"), exist_ok=True)
    rows = []
    for name in BRIEFS:
        text = open(os.path.join(HERE, "..", "briefs", name + ".md"), encoding="utf-8").read()
        for seed in a.seeds:
            path = os.path.join(root, "briefs", f"{name}_s{seed}.md")
            with open(path, "w", encoding="utf-8") as f:
                f.write(re.sub(r"^- seed:.*$", f"- seed: {seed}", text, flags=re.M))
            t0 = time.perf_counter()
            try:
                r = bts.brief_to_slice(path, os.path.join(root, f"{name}_s{seed}"), bts.qg.DEFAULT_EXE)
            except (RuntimeError, OSError, KeyError) as e:
                rows.append({"brief": name, "seed": seed, "error": str(e)[:300]})
                continue
            rows.append({"brief": name, "seed": seed, "first": r["gate_first"]["score"], "first_pass": r["gate_first"]["pass"],
                         "first_failures": [f["code"] + ":" + str(f["target"]) for f in r["gate_first"]["failures"]],
                         "refine_iterations": (r.get("refine") or {}).get("iterations", 0),
                         "final": r["gate_final"]["score"], "final_pass": r["gate_final"]["pass"],
                         "gpu_ms": r["gate_final"]["gpu_ms"], "p50_ms": r["gate_final"]["p50_ms"],
                         "walk_m": r["walk"]["moved_m"], "walk_pass": r["walk"]["pass"],
                         "validation": r["build_validation_errors"] + r["walk"]["validation_errors"],
                         "seconds": r["timings"]["slice_total_s"], "wall_s": round(time.perf_counter() - t0, 2)})
            print(json.dumps(rows[-1], ensure_ascii=False))
    ok = [r for r in rows if "error" not in r]
    summary = {"runs": len(rows), "errors": len(rows) - len(ok),
               "first_pass": sum(r["first_pass"] for r in ok), "final_pass": sum(r["final_pass"] for r in ok),
               "looped": sum(r["refine_iterations"] > 0 for r in ok), "walk_pass": sum(r["walk_pass"] for r in ok),
               "seconds_p50": statistics.median(r["seconds"] for r in ok) if ok else None,
               "seconds_max": max((r["seconds"] for r in ok), default=None),
               "first_score_min": min((r["first"] for r in ok), default=None),
               "gpu_ms_max": max((r["gpu_ms"] for r in ok), default=None),
               "p50_ms_max": max((r["p50_ms"] for r in ok), default=None)}
    with open(os.path.join(HERE, "..", "results", "slice_batch.json"), "w", encoding="utf-8") as f:
        json.dump({"summary": summary, "rows": rows}, f, indent=1, ensure_ascii=False)
    print(json.dumps(summary))
    return 0


if __name__ == "__main__":
    sys.exit(main())
