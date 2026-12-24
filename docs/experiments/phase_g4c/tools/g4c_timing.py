# Phase G4-c: repeats the timing cases round-robin and keeps the median round per case, so a burst of
# foreign GPU load hits one round of every case instead of all rounds of one.
#   python -P g4c_timing.py <cases.json> --rounds 3 --out <dir> [--only a,b] [--csv file]
import argparse
import csv
import json
import os
import statistics
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument("cases")
ap.add_argument("--rounds", type=int, default=3)
ap.add_argument("--out", required=True)
ap.add_argument("--only", default="")
ap.add_argument("--csv", default="")
a = ap.parse_args()
rows = {}
for r in range(a.rounds):
    out = os.path.join(a.out, f"round{r}")
    subprocess.run([sys.executable, "-P", os.path.join(HERE, "g4c_run.py"), a.cases, "--out", out, "--no-validation"]
                   + (["--only", a.only] if a.only else []), stdout=subprocess.DEVNULL, check=False)
    for c in json.load(open(os.path.join(out, "results.json"), encoding="utf-8")):
        rows.setdefault(c["name"], []).append(c.get("report") or {})
table = []
for name, reps in rows.items():
    reps = [x for x in reps if x.get("p50_ms")]
    if not reps:
        table.append({"case": name})
        continue
    gpu = [x["total_gpu_ms"] for x in reps]
    gi = [sum(p["gpu_time_ms"] for p in x["passes"] if p["pass_name"].startswith(("rtl_", "rt_"))) for x in reps]
    last = reps[-1]
    table.append({"case": name, "quality": last["quality"], "gi": last["gi"],
                  "render": f"{last['render_width']}x{last['render_height']}",
                  "gpu_ms": round(statistics.median(gpu), 2), "gpu_min": round(min(gpu), 2), "gpu_max": round(max(gpu), 2),
                  "gi_ms": round(statistics.median(gi), 2),
                  "frame_p50_ms": round(statistics.median(x["p50_ms"] for x in reps), 2),
                  "frame_p99_ms": round(statistics.median(x["p99_ms"] for x in reps), 2)})
    print(table[-1], flush=True)
if a.csv:
    with open(a.csv, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(max(table, key=len)))
        w.writeheader()
        w.writerows(table)
