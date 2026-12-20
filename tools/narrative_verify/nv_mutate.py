"""Item 208: soft-lock detection experiments for the verifiers.

  python tools/narrative_verify/nv_mutate.py <slice graph> --out results.json [--random 120]
         [--scale 2,4,6,8,10,12] [--timeout 60] [--fixtures dir]

1. Seeds: six deliberate soft-lock designs injected into the slice graph (typical authoring
   mistakes). Each must be detected by Z3 with a counterexample that replays to a stuck state.
2. Random mutants (seeded RNG): add a forbids, drop a requirement, add a requirement, shift a
   meter threshold. BFS is the ground truth; Z3 accuracy = agreement on the verdict.
3. Scaling: k independent investigation branches (3 clues + 1 deduction each, the final dialogue
   needs every deduction), safe and with a lockout in the last branch; BFS vs Z3 time until the
   state space explodes.
"""
from __future__ import annotations

import argparse
import copy
import json
import pathlib
import random
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import nv_bfs  # noqa: E402
from nv_model import GraphError, Model  # noqa: E402


def node(doc, nid):
    return next(n for n in doc["nodes"] if n["id"] == nid)


def seed_lockout_terrace(d):
    """Checking the phone first makes the tactical team seal the terrace."""
    node(d, "e_terrace_open").setdefault("forbids", []).append("c_phone")


def seed_dead_timer(d):
    """The stall line was cut and overwatch only reports after 90 minutes."""
    d["nodes"] = [n for n in d["nodes"] if n["id"] != "t_stall"]
    node(d, "ev_snipers_ready")["meter_min"] = [{"meter": "minutes", "value": 90}]


def seed_missing_setter(d):
    """Typo: overwatch sets 'sniper_ready' while the ending waits for 'sniper_green'."""
    d["facts"].append("sniper_ready")
    node(d, "ev_snipers_ready")["sets"] = ["sniper_ready"]


def seed_trust_floor(d):
    """Fail endings tightened: a hostile negotiator with mid trust has nowhere to go."""
    node(d, "end_fall")["meter_max"] = [{"meter": "trust", "value": 0}]
    node(d, "end_mira_hurt")["meter_max"] = [{"meter": "trust", "value": 0}]
    node(d, "ev_snipers_ready").setdefault("forbids", []).append("hostile")


def seed_exclusive_clues(d):
    """Glass and casing exclude each other (scene contamination) and the terrace needs both."""
    node(d, "c_casing").setdefault("forbids", []).append("c_glass")
    node(d, "c_glass").setdefault("forbids", []).append("c_casing")
    node(d, "e_terrace_open")["requires_all"] = ["c_glass", "c_casing"]


def seed_reconstruction_gate(d):
    """Reconstructing before opening the terrace hands the scene to forensics (terrace locked)."""
    node(d, "e_terrace_open").setdefault("forbids", []).append("r_trajectory")


SEEDS = [seed_lockout_terrace, seed_dead_timer, seed_missing_setter, seed_trust_floor, seed_exclusive_clues,
         seed_reconstruction_gate]


def run_both(doc, timeout):
    import nv_smt  # lazy: the seeds and graph builders work without z3-solver
    model = Model(doc)
    try:
        bfs = nv_bfs.check(model, timeout_s=timeout)
    except nv_bfs.Timeout as e:
        bfs = {"engine": "bfs", "error": str(e)}
    smt = nv_smt.check(model, timeout_s=timeout)
    for r in (bfs, smt):
        if r.get("counterexample") is not None:
            r["replay_stuck"] = not model.ended(model.replay(r["counterexample"]))
            r["cex_len"] = len(r["counterexample"])
    return model, bfs, smt


def mutate(doc, rng):
    d = copy.deepcopy(doc)
    nodes = d["nodes"]
    facts = [n["id"] for n in nodes] + d.get("facts", [])
    n = rng.choice(nodes)
    op = rng.choice(["add_forbid", "drop_require", "add_require", "shift_meter"])
    if op == "add_forbid":
        f = rng.choice(facts)
        if f == n["id"]:
            return None, op
        n.setdefault("forbids", []).append(f)
        desc = f"{n['id']} forbids {f}"
    elif op == "drop_require":
        if not n.get("requires_all"):
            return None, op
        f = n["requires_all"].pop(rng.randrange(len(n["requires_all"])))
        desc = f"{n['id']} no longer requires {f}"
    elif op == "add_require":
        f = rng.choice(facts)
        if f == n["id"]:
            return None, op
        n.setdefault("requires_all", []).append(f)
        desc = f"{n['id']} requires {f}"
    else:
        key = rng.choice(["meter_min", "meter_max"])
        if not n.get(key):
            return None, op
        t = rng.choice(n[key])
        t["value"] += rng.choice([-30, -15, 15, 30])
        desc = f"{n['id']} {key} {t['meter']} -> {t['value']}"
    try:
        Model(d)
    except GraphError:
        return None, op
    return (d, desc), op


def branch_graph(k, lockout):
    nodes, deds = [], []
    for b in range(k):
        for c in range(3):
            nodes.append({"id": f"b{b}_c{c}", "kind": "clue", "meter_add": [{"meter": "minutes", "delta": 1}]})
        if lockout and b == k - 1:
            nodes[-2]["forbids"] = [f"b{b}_c0"]  # c1 is gone once c0 was found
        nodes.append({"id": f"b{b}_d", "kind": "deduction", "requires_all": [f"b{b}_c0", f"b{b}_c1", f"b{b}_c2"]})
        deds.append(f"b{b}_d")
    nodes.append({"id": "final", "kind": "dialogue", "requires_all": deds})
    nodes.append({"id": "end_solved", "kind": "ending", "requires_all": ["final"]})
    return {"schema": "yunreal.narrative/1", "id": f"branches_{k}{'_lock' if lockout else ''}",
            "meters": [{"id": "minutes", "initial": 0}], "nodes": nodes}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("graph")
    ap.add_argument("--out", required=True)
    ap.add_argument("--random", type=int, default=120)
    ap.add_argument("--scale", default="1,2,3,4,5,6,7,8,10,12,16")
    ap.add_argument("--timeout", type=float, default=60.0)
    ap.add_argument("--fixtures")
    a = ap.parse_args()
    base = json.loads(pathlib.Path(a.graph).read_text(encoding="utf-8"))
    out = {"seeds": [], "random": [], "scale": []}
    fixtures = []
    _, bfs, smt = run_both(base, a.timeout)
    out["slice"] = {"bfs": bfs, "z3": smt}
    print(f"slice: bfs {bfs.get('softlock')} {bfs.get('time_ms', 0):.0f} ms | z3 {smt.get('softlock')} "
          f"{smt.get('time_ms', 0):.0f} ms")
    for fn in SEEDS:
        d = copy.deepcopy(base)
        fn(d)
        _, bfs, smt = run_both(d, a.timeout)
        row = {"seed": fn.__name__, "why": fn.__doc__, "bfs": bfs, "z3": smt}
        out["seeds"].append(row)
        print(f"{fn.__name__}: bfs {bfs.get('softlock')} ({bfs.get('cex_len')}) {bfs.get('time_ms', 0):.0f} ms | "
              f"z3 {smt.get('softlock')} ({smt.get('cex_len')}) {smt.get('time_ms', 0):.0f} ms")
        if smt.get("counterexample") is not None:
            fixtures.append({"seed": fn.__name__, "graph": d, "counterexample": smt["counterexample"]})
    rng = random.Random(208)
    tries = 0
    while len(out["random"]) < a.random and tries < a.random * 20:
        tries += 1
        res, op = mutate(base, rng)
        if res is None:
            continue
        d, desc = res
        _, bfs, smt = run_both(d, a.timeout)
        out["random"].append({"op": op, "mutation": desc, "bfs": bfs.get("softlock"), "z3": smt.get("softlock"),
                              "bfs_ms": bfs.get("time_ms"), "z3_ms": smt.get("time_ms"),
                              "bfs_cex": bfs.get("cex_len"), "z3_cex": smt.get("cex_len"),
                              "z3_replay_stuck": smt.get("replay_stuck"), "z3_iterations": smt.get("iterations")})
    for k in [int(x) for x in a.scale.split(",") if x]:
        for lock in (False, True):
            _, bfs, smt = run_both(branch_graph(k, lock), a.timeout)
            row = {"k": k, "lockout": lock, "nodes": 4 * k + 2, "bfs_states": bfs.get("states"),
                   "bfs_ms": bfs.get("time_ms"), "bfs_error": bfs.get("error"), "bfs": bfs.get("softlock"),
                   "z3_ms": smt.get("time_ms"), "z3_error": smt.get("error"), "z3": smt.get("softlock"),
                   "z3_iterations": smt.get("iterations"), "bfs_cex": bfs.get("cex_len"), "z3_cex": smt.get("cex_len")}
            out["scale"].append(row)
            print(f"k={k} lock={lock}: bfs {row['bfs']} {row['bfs_states']} st {row['bfs_ms'] or 0:.0f} ms "
                  f"{row['bfs_error'] or ''} | z3 {row['z3']} {row['z3_ms'] or 0:.0f} ms it {row['z3_iterations']}")
    rnd = out["random"]
    labelled = [r for r in rnd if r["bfs"] is not None and r["z3"] is not None]
    out["summary"] = {
        "seeds_detected": sum(1 for r in out["seeds"] if r["z3"].get("softlock") and r["z3"].get("replay_stuck")),
        "seeds_total": len(out["seeds"]),
        "seeds_bfs_softlock": sum(1 for r in out["seeds"] if r["bfs"].get("softlock")),
        "random_total": len(rnd), "random_labelled": len(labelled),
        "random_softlock": sum(1 for r in labelled if r["bfs"]),
        "random_agree": sum(1 for r in labelled if r["bfs"] == r["z3"]),
        "random_false_negative": sum(1 for r in labelled if r["bfs"] and not r["z3"]),
        "random_false_positive": sum(1 for r in labelled if not r["bfs"] and r["z3"]),
        "random_z3_ms_max": max((r["z3_ms"] or 0 for r in rnd), default=0),
        "random_bfs_ms_max": max((r["bfs_ms"] or 0 for r in rnd), default=0),
    }
    print(json.dumps(out["summary"], indent=1))
    pathlib.Path(a.out).write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    if a.fixtures:
        pathlib.Path(a.fixtures).write_text(json.dumps({"seeds": fixtures}, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
