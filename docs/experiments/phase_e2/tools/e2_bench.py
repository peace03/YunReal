# Item 212 (Phase E2): runs the ozz / garment unit benches (release) and stores every E2METRIC line.
#   python -P docs/experiments/phase_e2/tools/e2_bench.py [--runs 3] [--shots <dir>]
# Output: docs/experiments/phase_e2/results/e2_metrics.txt (raw lines of every run) and e2_metrics.json
# (parsed key=value records per run; the LOG table uses the median of runs for timing fields).
import argparse
import json
import os
import re
import statistics
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
E2 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E2, "..", "..", ".."))
EXE = os.path.join(REPO, "build", "windows-msvc-release", "tests", "unit", "anim_vfx", "yr_anim_vfx_tests.exe")
KV = re.compile(r"([A-Za-z_0-9]+)=([^\s]+)")


def parse(line):
    body = line.split(None, 2)
    rec = {"metric": body[1]}
    for k, v in KV.findall(line):
        try:
            rec[k] = float(v)
        except ValueError:
            rec[k] = v
    return rec


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--shots", default="")
    a = ap.parse_args()
    raw, runs = [], []
    for r in range(a.runs):
        env = dict(os.environ)
        env.pop("YR_E2_SHOTS", None)
        if a.shots and r == 0:
            os.makedirs(a.shots, exist_ok=True)
            env["YR_E2_SHOTS"] = a.shots
        recs = []
        for tags in ("[ozz][212]", "[garment-bench][212]"):
            out = subprocess.run([EXE, tags], cwd=REPO, env=env, capture_output=True, text=True, check=True).stdout
            for line in out.splitlines():
                if line.startswith("E2METRIC"):
                    raw.append(f"run{r} {line}")
                    recs.append(parse(line))
        runs.append(recs)
        print(f"run {r}: {len(recs)} metrics", flush=True)
    os.makedirs(os.path.join(E2, "results"), exist_ok=True)
    with open(os.path.join(E2, "results", "e2_metrics.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(raw) + "\n")
    # Median of runs for every numeric field, keyed by metric + identifying string/count fields.
    groups = {}
    for recs in runs:
        for rec in recs:
            key = tuple((k, v) for k, v in rec.items() if isinstance(v, str) or k in ("chars", "tol_m", "frames"))
            groups.setdefault(key, []).append(rec)
    median = []
    for key, recs in groups.items():
        m = dict(key)
        for k in recs[0]:
            if k not in m and all(isinstance(r.get(k), float) for r in recs):
                m[k] = statistics.median(r[k] for r in recs)
        m["runs"] = len(recs)
        median.append(m)
    with open(os.path.join(E2, "results", "e2_metrics.json"), "w", encoding="utf-8") as f:
        json.dump({"exe": "release yr_anim_vfx_tests.exe", "runs": a.runs, "median": median, "per_run": runs}, f, indent=1)


if __name__ == "__main__":
    main()
