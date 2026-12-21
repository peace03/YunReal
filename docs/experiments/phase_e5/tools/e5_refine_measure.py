# Item 215 (Phase E5): quality gate + refine loop proof on samples/upsilon/upsilon_core (release player).
#   clean        quality_gate.py on the untouched scene (must pass: the budget/sightline config is sane)
#   <defect>     refine_loop.py per seeded defect (missing_collider, blocked_sightline, over_budget) and all
#                three at once (combined); each ends with a re-check in a fresh player session
# Work dirs go to out/refine (git-ignored); summaries to results/refine_summary.json; the ViewValveRoom
# lit captures before (it0) and after (final) go to shots/ (jpg) for the blocked_sightline and combined runs.
#   python -P docs/experiments/phase_e5/tools/e5_refine_measure.py [--exe <player>] [--runs 1]
import argparse
import importlib.util
import json
import os
import time

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
E5 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E5, "..", "..", ".."))


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


rl = load("refine_loop", os.path.join(REPO, "scripts", "refine_loop.py"))
qg = rl.qg
CONFIG = os.path.join(REPO, "scripts", "quality_gates", "upsilon_core.json")
DEFECTS = ["missing_collider", "blocked_sightline", "over_budget"]


def ops(name):
    with open(os.path.join(E5, "defects", f"{name}.json"), encoding="utf-8") as f:
        return json.load(f)["ops"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--runs", type=int, default=1)
    a = ap.parse_args()
    out_root = os.path.join(E5, "out", "refine")
    summary = {"exe": a.exe, "config": "scripts/quality_gates/upsilon_core.json", "runs": []}
    for run in range(a.runs):
        t0 = time.time()
        clean = qg.run_gate(CONFIG, a.exe, os.path.join(out_root, f"r{run}", "clean"), tag="clean")
        row = {"run": run, "clean": {"score": clean["score"], "pass": clean["pass"], "elapsed_s": clean["elapsed_s"],
                                     "gpu_ms": clean["categories"]["budget"]["metrics"]["gpu_ms"],
                                     "p50_ms": clean["categories"]["budget"]["metrics"]["p50_ms"],
                                     "failures": clean["failures"]}, "defects": {}}
        cases = [(d, ops(d)) for d in DEFECTS] + [("combined", [o for d in DEFECTS for o in ops(d)])]
        for name, defect in cases:
            out = os.path.join(out_root, f"r{run}", name)
            r = rl.refine(CONFIG, a.exe, out, defect)
            row["defects"][name] = {"fixed": r["fixed"], "iterations": r["iterations"], "elapsed_s": r["elapsed_s"],
                                    "scores": [h["score"] for h in r["history"]], "final_score": r["final"]["score"],
                                    "initial_failures": r["history"][0]["failures"],
                                    "steps": [{"iteration": s["iteration"], "notes": [f["note"] for f in s.get("fixes", {}).values()],
                                               "score_before": s.get("score_before"), "score_after": s.get("score_after"),
                                               "rolled_back": s.get("rolled_back", False)} for s in r["steps"]],
                                    "accepted_fixes": r["accepted_fixes"],
                                    "gpu_ms": [h["gpu_ms"] for h in r["history"]] + [r["final"]["gpu_ms"]],
                                    "final_failures": r["final"]["failures"]}
            if run == 0 and name in ("blocked_sightline", "combined"):
                shots = os.path.join(E5, "shots")
                os.makedirs(shots, exist_ok=True)
                for tag, label in (("it0", "before"), ("final", "after")):
                    src = os.path.join(out, "cap", tag, "ViewValveRoom", "lit.png")
                    if os.path.isfile(src):
                        Image.open(src).convert("RGB").save(os.path.join(shots, f"refine_{name}_{label}.jpg"), quality=85)
            print(name, json.dumps({k: row["defects"][name][k] for k in ("fixed", "iterations", "scores", "elapsed_s")}), flush=True)
        row["elapsed_s"] = round(time.time() - t0, 1)
        summary["runs"].append(row)
    os.makedirs(os.path.join(E5, "results"), exist_ok=True)
    with open(os.path.join(E5, "results", "refine_summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1, ensure_ascii=False)


if __name__ == "__main__":
    main()
