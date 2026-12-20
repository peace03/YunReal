"""Item 208: soft-lock verifier CLI for `*.yun.narrative.json` graphs (no engine link).

  python tools/narrative_verify/narrative_verify.py <graph.json> [--engine z3|bfs|both]
         [--timeout 10] [--json out.json]

A soft-lock is a reachable state without an ending from which no ending is reachable. Exit code:
0 = no soft-lock, 1 = soft-lock (counterexample printed), 2 = input error / timeout / engines
disagree. `--engine both` runs the Z3 CEGAR checker and the explicit BFS baseline and compares.
Z3: pip install z3-solver (MIT). Without z3 only `--engine bfs` works.
"""
from __future__ import annotations

import argparse
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import nv_bfs  # noqa: E402
from nv_model import GraphError, load  # noqa: E402


def run(path, engine="z3", timeout=10.0) -> dict:
    model = load(path)
    out = {"graph": model.id, "nodes": len(model.nodes), "facts": len(model.fact_names),
           "endings": [model.nodes[e].id for e in model.endings], "results": {}}
    if engine in ("bfs", "both"):
        try:
            out["results"]["bfs"] = nv_bfs.check(model, timeout_s=timeout)
        except nv_bfs.Timeout as e:
            out["results"]["bfs"] = {"engine": "bfs", "error": str(e)}
    if engine in ("z3", "both"):
        import nv_smt  # imported lazily: z3 is optional for the BFS baseline
        out["results"]["z3"] = nv_smt.check(model, timeout_s=timeout)
    verdicts = {k: r["softlock"] for k, r in out["results"].items() if "softlock" in r}
    out["softlock"] = any(verdicts.values()) if verdicts else None
    out["agree"] = len(set(verdicts.values())) <= 1
    for r in out["results"].values():
        if r.get("counterexample") is not None:
            final = model.replay(r["counterexample"])  # the cex must replay under the shared semantics
            r["replay_ok"] = not model.ended(final)
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("graph")
    ap.add_argument("--engine", choices=("z3", "bfs", "both"), default="z3")
    ap.add_argument("--timeout", type=float, default=10.0)
    ap.add_argument("--json")
    a = ap.parse_args(argv)
    try:
        out = run(a.graph, a.engine, a.timeout)
    except (GraphError, OSError, KeyError, json.JSONDecodeError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    for name, r in out["results"].items():
        if "error" in r:
            print(f"[{name}] error: {r['error']} ({r.get('time_ms', 0):.0f} ms)")
            continue
        extra = f"states {r['states']}" if name == "bfs" else f"iterations {r['iterations']}"
        print(f"[{name}] soft-lock: {'YES' if r['softlock'] else 'no'}  {r['time_ms']:.1f} ms  {extra}")
        if r["softlock"]:
            print(f"  counterexample ({len(r['counterexample'])} steps): {' -> '.join(r['counterexample'])}")
            print(f"  stuck state: meters {r['state']['meters']}")
    if any("error" in r for r in out["results"].values()) or not out["agree"]:
        return 2
    return 1 if out["softlock"] else 0


if __name__ == "__main__":
    sys.exit(main())
