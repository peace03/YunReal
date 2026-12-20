"""Item 208: narrative graph model for the soft-lock verifiers.

Same semantics as engine/narrative/include/yunreal/narrative/narrative_graph.hpp:
facts are only added, every node fires at most once, endings end the scene. A state is
(fact bit mask, meter tuple). Node i's own fact is bit i; declared facts follow the nodes.
"""
from __future__ import annotations

import json
import pathlib
import re
from dataclasses import dataclass, field

KINDS = ("clue", "deduction", "dialogue", "event", "ending")
NAME = re.compile(r"^[A-Za-z0-9_]{1,96}$")


class GraphError(ValueError):
    pass


@dataclass
class Node:
    idx: int
    id: str
    kind: str
    req_all: list[int] = field(default_factory=list)
    req_any: list[int] = field(default_factory=list)
    forbids: list[int] = field(default_factory=list)
    mmin: list[tuple[int, int]] = field(default_factory=list)
    mmax: list[tuple[int, int]] = field(default_factory=list)
    sets: list[int] = field(default_factory=list)
    add: list[tuple[int, int]] = field(default_factory=list)
    set_mask: int = 0


class Model:
    def __init__(self, doc: dict):
        if doc.get("schema", "yunreal.narrative/1") != "yunreal.narrative/1":
            raise GraphError("schema must be yunreal.narrative/1")
        self.doc = doc
        self.id = doc.get("id", "")
        nodes = doc.get("nodes", [])
        if not nodes:
            raise GraphError("graph has no nodes")
        self.fact_names: list[str] = []
        self.fact_index: dict[str, int] = {}
        for name in [n["id"] for n in nodes] + list(doc.get("facts", [])):
            if not NAME.match(name) or name in self.fact_index:
                raise GraphError(f"invalid or duplicate fact / node id: {name}")
            self.fact_index[name] = len(self.fact_names)
            self.fact_names.append(name)
        self.meter_names = [m["id"] for m in doc.get("meters", [])]
        self.meter_init = tuple(int(m.get("initial", 0)) for m in doc.get("meters", []))
        meter_index = {m: i for i, m in enumerate(self.meter_names)}

        def facts(names, nid):
            try:
                return sorted({self.fact_index[n] for n in names})
            except KeyError as e:
                raise GraphError(f"{nid} references unknown fact {e}") from None

        def meters(terms, key, nid):
            try:
                return [(meter_index[t["meter"]], int(t.get(key, 0))) for t in terms]
            except KeyError as e:
                raise GraphError(f"{nid} references unknown meter {e}") from None

        self.nodes: list[Node] = []
        for i, n in enumerate(nodes):
            kind = n.get("kind", "clue")
            if kind not in KINDS:
                raise GraphError(f"{n['id']}: bad kind {kind}")
            node = Node(i, n["id"], kind,
                        facts(n.get("requires_all", []), n["id"]), facts(n.get("requires_any", []), n["id"]),
                        facts(n.get("forbids", []), n["id"]),
                        meters(n.get("meter_min", []), "value", n["id"]),
                        meters(n.get("meter_max", []), "value", n["id"]),
                        sorted(set(facts(n.get("sets", []), n["id"])) | {i}),
                        meters(n.get("meter_add", []), "delta", n["id"]))
            node.set_mask = sum(1 << f for f in node.sets)
            self.nodes.append(node)
        self.endings = [n.idx for n in self.nodes if n.kind == "ending"]
        if not self.endings:
            raise GraphError("graph needs at least one ending")
        self.ending_mask = sum(1 << e for e in self.endings)
        self._check_acyclic()

    def _check_acyclic(self):
        n = len(self.nodes)
        out = [[] for _ in range(n)]
        indeg = [0] * n
        for node in self.nodes:
            for f in node.req_all + node.req_any:
                if f < n and f != node.idx:
                    out[f].append(node.idx)
                    indeg[node.idx] += 1
            if node.idx in node.req_all:
                raise GraphError(f"{node.id} requires itself")
        queue = [i for i in range(n) if indeg[i] == 0]
        k = 0
        while k < len(queue):
            for w in out[queue[k]]:
                indeg[w] -= 1
                if indeg[w] == 0:
                    queue.append(w)
            k += 1
        if k != n:
            raise GraphError("requires cycle")

    # -- semantics -------------------------------------------------------------------------
    def initial(self):
        return (0, self.meter_init)

    def ended(self, state) -> bool:
        return (state[0] & self.ending_mask) != 0

    def enabled(self, state, i: int) -> bool:
        bits, m = state
        if bits & self.ending_mask:
            return False
        n = self.nodes[i]
        if (bits >> n.idx) & 1:
            return False
        for f in n.req_all:
            if not (bits >> f) & 1:
                return False
        if n.req_any and not any((bits >> f) & 1 for f in n.req_any):
            return False
        for f in n.forbids:
            if (bits >> f) & 1:
                return False
        for j, v in n.mmin:
            if m[j] < v:
                return False
        for j, v in n.mmax:
            if m[j] > v:
                return False
        return True

    def fire(self, state, i: int):
        bits, m = state
        n = self.nodes[i]
        if n.add:
            mm = list(m)
            for j, d in n.add:
                mm[j] += d
            m = tuple(mm)
        return (bits | n.set_mask, m)

    def successors(self, state):
        for i in range(len(self.nodes)):
            if self.enabled(state, i):
                yield i, self.fire(state, i)

    def replay(self, ids):
        s = self.initial()
        for nid in ids:
            i = self.fact_index.get(nid)
            if i is None or i >= len(self.nodes) or not self.enabled(s, i):
                raise GraphError(f"replay: {nid} not enabled")
            s = self.fire(s, i)
        return s

    def describe(self, state) -> dict:
        bits, m = state
        return {"facts": [f for k, f in enumerate(self.fact_names) if (bits >> k) & 1],
                "meters": dict(zip(self.meter_names, m))}


def load(path) -> Model:
    return Model(json.loads(pathlib.Path(path).read_text(encoding="utf-8")))
