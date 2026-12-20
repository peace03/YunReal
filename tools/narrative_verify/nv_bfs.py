"""Item 208: explicit-state BFS soft-lock checker (baseline).

Forward BFS over every reachable state, then backward co-reachability from the ended states.
A soft-lock is a reachable, not ended state outside the co-reachable set; the counterexample is
the shortest firing sequence to the shallowest such state (BFS parents).
"""
from __future__ import annotations

import time
from collections import deque

from nv_model import Model


class Timeout(RuntimeError):
    pass


def check(model: Model, timeout_s: float = 60.0, max_states: int = 5_000_000) -> dict:
    t0 = time.perf_counter()
    start = model.initial()
    index = {start: 0}
    states = [start]
    parent = [(-1, -1)]
    preds: list[list[int]] = [[]]
    q = deque([0])
    edges = 0
    while q:
        k = q.popleft()
        s = states[k]
        for node, t in model.successors(s):
            edges += 1
            j = index.get(t)
            if j is None:
                j = len(states)
                index[t] = j
                states.append(t)
                parent.append((k, node))
                preds.append([])
                q.append(j)
                if len(states) > max_states:
                    raise Timeout(f"more than {max_states} states")
            preds[j].append(k)
        if (len(states) & 0x3FFF) == 0 and time.perf_counter() - t0 > timeout_s:
            raise Timeout(f"BFS timeout after {len(states)} states")
    t_fwd = time.perf_counter()
    good = bytearray(len(states))
    stack = [k for k, s in enumerate(states) if model.ended(s)]
    for k in stack:
        good[k] = 1
    while stack:
        k = stack.pop()
        for p in preds[k]:
            if not good[p]:
                good[p] = 1
                stack.append(p)
    locks = [k for k, s in enumerate(states) if not good[k] and not model.ended(s)]
    out = {"engine": "bfs", "states": len(states), "edges": edges, "softlock_states": len(locks),
           "softlock": bool(locks), "forward_ms": (t_fwd - t0) * 1e3}
    if locks:
        k = locks[0]  # BFS order: shallowest first
        path = []
        while parent[k][0] >= 0:
            path.append(model.nodes[parent[k][1]].id)
            k = parent[k][0]
        path.reverse()
        out["counterexample"] = path
        out["state"] = model.describe(states[locks[0]])
    out["time_ms"] = (time.perf_counter() - t0) * 1e3
    return out
