"""Item 208: Z3 (MIT, z3-solver) soft-lock checker: bounded model checking + CEGAR.

Every node fires at most once, so any firing sequence is at most len(nodes) long and the
unrolling is exact (no bound guess). Solver A unrolls K = (non-ending nodes) steps from the
initial state (one node or a trailing stutter per step) and asks for a reachable, not ended state
s = (F[K], M[K]). Solver B unrolls from a free state and checks, under assumptions fixing s,
whether some ending fires. If yes, the shortest witness plan is generalised into a formula over s
(plan_formula: the plan still works when steps whose node already fired are skipped) and A blocks
every state it covers. If B is unsat, s is a soft-lock and A's path is the counterexample. Sound and complete for the one-shot, add-only semantics of nv_model.
"""
from __future__ import annotations

import time

import z3

from nv_model import Model


def independent_pairs(model: Model, nodes: list[int]) -> list[tuple[int, int]]:
    """(a, b) with b < a where neither node writes what the other reads (facts or meters)."""
    reads, writes, mreads, mwrites = {}, {}, {}, {}
    for i in nodes:
        n = model.nodes[i]
        reads[i] = set(n.req_all) | set(n.req_any) | set(n.forbids) | {n.idx}
        writes[i] = set(n.sets)
        mreads[i] = {j for j, _ in n.mmin} | {j for j, _ in n.mmax}
        mwrites[i] = {j for j, d in n.add if d != 0}
    out = []
    for a in nodes:
        for b in nodes:
            if b >= a or model.nodes[a].kind == "ending" or model.nodes[b].kind == "ending":
                continue
            if writes[a] & reads[b] or writes[b] & reads[a] or mwrites[a] & mreads[b] or mwrites[b] & mreads[a]:
                continue
            out.append((a, b))
    return out


def meter_width(model: Model) -> int:
    """Signed width that holds |initial| + sum |deltas| and every threshold without overflow."""
    bound = max([abs(v) for v in model.meter_init] + [0])
    bound += sum(abs(d) for n in model.nodes for _, d in n.add)
    bound += max([abs(v) for n in model.nodes for _, v in n.mmin + n.mmax] + [0])
    return max(8, bound.bit_length() + 2)


class _Unroll:
    """Steps 0..k of the transition relation; P[t] in [0, len(nodes)] (len = stutter)."""

    def __init__(self, model: Model, k: int, tag: str, nodes: list[int], free_init: bool):
        self.m = model
        nf = len(model.fact_names)
        nm = len(model.meter_names)
        self.nodes = nodes
        self.F = [[z3.Bool(f"{tag}F{t}_{f}") for f in range(nf)] for t in range(k + 1)]
        # Meters as bit-vectors just wide enough for every reachable value and threshold: the
        # whole query is then propositional after bit-blasting (QF_BV), which CDCL solves much
        # faster than the LIA encoding of the same unrolling.
        width = meter_width(model)
        self.M = [[z3.BitVec(f"{tag}M{t}_{j}", width) for j in range(nm)] for t in range(k + 1)]
        # One-hot step choice: X[t][i] fires node nodes[i] at step t, S[t] = stutter.
        self.X = [[z3.Bool(f"{tag}X{t}_{i}") for i in nodes] for t in range(k)]
        self.S = [z3.Bool(f"{tag}S{t}") for t in range(k)]
        self.pos = {node: i for i, node in enumerate(nodes)}
        self.c = []
        if not free_init:
            self.c += [z3.Not(v) for v in self.F[0]]
            self.c += [self.M[0][j] == model.meter_init[j] for j in range(nm)]
        setters = [[] for _ in range(nf)]
        adders = [[] for _ in range(nm)]
        for i in nodes:
            for f in model.nodes[i].sets:
                setters[f].append(i)
            for j, d in model.nodes[i].add:
                adders[j].append((i, d))
        for t in range(k):
            self.c.append(z3.PbEq([(x, 1) for x in self.X[t]] + [(self.S[t], 1)], 1))
            if t + 1 < k:
                self.c.append(z3.Implies(self.S[t], self.S[t + 1]))
            if model.endings:
                self.c.append(z3.Implies(z3.Or([self.F[t][e] for e in model.endings]), self.S[t]))
            for i in nodes:
                self.c.append(z3.Implies(self.pick(t, i), self.enabled(t, i)))
            for f in range(nf):
                fire = [self.pick(t, i) for i in setters[f]]
                self.c.append(self.F[t + 1][f] == (z3.Or([self.F[t][f]] + fire) if fire else self.F[t][f]))
            for j in range(nm):
                nxt = self.M[t][j]
                for i, d in adders[j]:
                    nxt = z3.If(self.pick(t, i), self.M[t][j] + d, nxt)
                self.c.append(self.M[t + 1][j] == nxt)
        # Partial-order reduction: two statically independent nodes commute (add-only facts,
        # additive meters), so of `a then b` and `b then a` only the increasing order is kept.
        for t in range(k - 1):
            for a, b in independent_pairs(model, nodes):
                self.c.append(z3.Not(z3.And(self.pick(t, a), self.pick(t + 1, b))))

    def pick(self, t: int, i: int):
        return self.X[t][self.pos[i]]

    def path(self, mdl) -> list[int]:
        out = []
        for t in range(len(self.X)):
            for i, x in zip(self.nodes, self.X[t]):
                if z3.is_true(mdl.eval(x, model_completion=True)):
                    out.append(i)
        return out

    def enabled(self, t: int, i: int):
        n = self.m.nodes[i]
        F, M = self.F[t], self.M[t]
        terms = [z3.Not(F[n.idx])]
        terms += [F[f] for f in n.req_all]
        if n.req_any:
            terms.append(z3.Or([F[f] for f in n.req_any]))
        terms += [z3.Not(F[f]) for f in n.forbids]
        terms += [M[j] >= v for j, v in n.mmin]  # BitVec >= / <= are signed
        terms += [M[j] <= v for j, v in n.mmax]
        return z3.And(terms)


def plan_formula(model: Model, plan: list[int], s_f, s_m):
    """Phi(s): the witness `plan` reaches its ending from s when every step may be skipped if its
    node already fired (facts are add-only, so a fired node's facts and meter deltas are already
    in s). Built by symbolic execution over s; every state satisfying Phi is not a soft-lock, so
    A blocks Not(Phi). Much stronger than blocking the single state or a plain regression cube:
    one plan typically covers every state that is "earlier on the same storyline"."""
    facts = list(s_f)
    meters = list(s_m)
    conds = []
    for i in plan:
        n = model.nodes[i]
        en = [z3.Not(facts[n.idx])] + [facts[f] for f in n.req_all]
        if n.req_any:
            en.append(z3.Or([facts[f] for f in n.req_any]))
        en += [z3.Not(facts[f]) for f in n.forbids]
        en += [meters[j] >= v for j, v in n.mmin] + [meters[j] <= v for j, v in n.mmax]
        enabled = z3.And(en)
        if n.kind == "ending":
            conds.append(enabled)
            break
        conds.append(z3.Or(facts[n.idx], enabled))
        fires = z3.Not(facts[n.idx])
        for f in n.sets:
            facts[f] = z3.Or(facts[f], fires)
        for j, d in n.add:
            meters[j] = z3.If(fires, meters[j] + d, meters[j])
    return z3.And(conds)


def check(model: Model, timeout_s: float = 60.0, max_iterations: int = 200_000) -> dict:
    t0 = time.perf_counter()
    n_nodes = len(model.nodes)
    plain = [i for i in range(n_nodes) if model.nodes[i].kind != "ending"]
    k_a = max(1, len(plain))
    a = _Unroll(model, k_a, "a", plain, free_init=False)
    sa = z3.SolverFor("QF_BV")
    sa.add(a.c)
    b = _Unroll(model, n_nodes, "b", list(range(n_nodes)), free_init=True)
    sb = z3.SolverFor("QF_BV")
    sb.add(b.c)
    # Shortest witness first (iterative deepening): short paths regress into small cubes.
    goal_at = [z3.Bool(f"goal_{t}") for t in range(n_nodes + 1)]
    for t in range(n_nodes + 1):
        sb.add(z3.Implies(goal_at[t], z3.Or([b.F[t][e] for e in model.endings])))
    meter_lits: dict[tuple[int, int], z3.BoolRef] = {}
    s_f, s_m = a.F[k_a], a.M[k_a]
    iterations = 0
    t_build = time.perf_counter()
    while True:
        remaining = timeout_s - (time.perf_counter() - t0)
        if remaining <= 0 or iterations >= max_iterations:
            return {"engine": "z3", "error": "timeout", "iterations": iterations,
                    "time_ms": (time.perf_counter() - t0) * 1e3}
        sa.set("timeout", max(1, int(remaining * 1000)))
        r = sa.check()
        if r == z3.unsat:
            return {"engine": "z3", "softlock": False, "iterations": iterations,
                    "build_ms": (t_build - t0) * 1e3, "time_ms": (time.perf_counter() - t0) * 1e3}
        if r != z3.sat:
            return {"engine": "z3", "error": "timeout", "iterations": iterations,
                    "time_ms": (time.perf_counter() - t0) * 1e3}
        iterations += 1
        mdl = sa.model()
        bits = sum(1 << f for f, v in enumerate(s_f) if z3.is_true(mdl.eval(v, model_completion=True)))
        meters = tuple(mdl.eval(v, model_completion=True).as_signed_long() for v in s_m)
        assumptions = [b.F[0][f] if (bits >> f) & 1 else z3.Not(b.F[0][f]) for f in range(len(s_f))]
        for j, v in enumerate(meters):
            lit = meter_lits.get((j, v))
            if lit is None:
                lit = z3.Bool(f"mlit_{j}_{v}")
                sb.add(z3.Implies(lit, b.M[0][j] == v))
                meter_lits[(j, v)] = lit
            assumptions.append(lit)
        sb.set("timeout", max(1, int(remaining * 1000)))
        rb = z3.unsat
        for depth in range(1, n_nodes + 1):
            rb = sb.check(*assumptions, goal_at[depth])
            if rb != z3.unsat:
                break
        if rb == z3.unsat:
            path = [model.nodes[i].id for i in a.path(mdl)]
            return {"engine": "z3", "softlock": True, "iterations": iterations, "counterexample": path,
                    "state": model.describe((bits, meters)), "build_ms": (t_build - t0) * 1e3,
                    "time_ms": (time.perf_counter() - t0) * 1e3}
        if rb != z3.sat:
            return {"engine": "z3", "error": "timeout", "iterations": iterations,
                    "time_ms": (time.perf_counter() - t0) * 1e3}
        mb = sb.model()
        wpath = b.path(mb)
        # Two generalisations: the witness from s, and the whole storyline (A's path to s, then the
        # witness), which with skippable steps also covers every state earlier on that storyline.
        story = a.path(mdl) + wpath
        sa.add(z3.Not(z3.Or(plan_formula(model, wpath, s_f, s_m), plan_formula(model, story, s_f, s_m))))
