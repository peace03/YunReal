"""Item 208: self-test of the soft-lock verifiers (ctest narrative_verify_selftest).

BFS cases always run; Z3 cases skip when z3-solver is not installed.
"""
import copy
import json
import pathlib
import sys
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import nv_bfs  # noqa: E402
import nv_mutate  # noqa: E402  (only uses z3 inside its checker functions)
from nv_model import GraphError, Model  # noqa: E402

SLICE = HERE.parents[1] / "samples" / "skyline42" / "narrative" / "skyline42_hostage.yun.narrative.json"

try:
    import nv_smt  # noqa: E402
    HAVE_Z3 = True
except ImportError:  # pragma: no cover - environment dependent
    HAVE_Z3 = False


def tiny(lockout):
    nodes = [{"id": "a", "kind": "clue"}, {"id": "b", "kind": "clue"},
             {"id": "d", "kind": "deduction", "requires_all": ["a", "b"]},
             {"id": "end", "kind": "ending", "requires_all": ["d"]}]
    if lockout:
        nodes[1]["forbids"] = ["a"]
    return {"schema": "yunreal.narrative/1", "id": "tiny", "nodes": nodes}


class Bfs(unittest.TestCase):
    def test_slice_has_no_softlock(self):
        doc = json.loads(SLICE.read_text(encoding="utf-8"))
        r = nv_bfs.check(Model(doc), timeout_s=60)
        self.assertFalse(r["softlock"])
        self.assertGreater(r["states"], 1000)

    def test_lockout_found_with_shortest_cex(self):
        m = Model(tiny(True))
        r = nv_bfs.check(m)
        self.assertTrue(r["softlock"])
        self.assertEqual(r["counterexample"], ["a"])
        self.assertFalse(m.ended(m.replay(r["counterexample"])))

    def test_every_seed_is_a_softlock(self):
        base = json.loads(SLICE.read_text(encoding="utf-8"))
        for fn in nv_mutate.SEEDS:
            d = copy.deepcopy(base)
            fn(d)
            self.assertTrue(nv_bfs.check(Model(d), timeout_s=60)["softlock"], fn.__name__)

    def test_invalid_graphs_rejected(self):
        bad = tiny(False)
        bad["nodes"][0]["requires_all"] = ["d"]  # a -> d -> a
        with self.assertRaises(GraphError):
            Model(bad)
        bad = tiny(False)
        bad["nodes"][3]["kind"] = "clue"
        with self.assertRaises(GraphError):
            Model(bad)


@unittest.skipUnless(HAVE_Z3, "z3-solver not installed")
class Z3(unittest.TestCase):
    def test_tiny(self):
        self.assertFalse(nv_smt.check(Model(tiny(False)))["softlock"])
        m = Model(tiny(True))
        r = nv_smt.check(m)
        self.assertTrue(r["softlock"])
        self.assertFalse(m.ended(m.replay(r["counterexample"])))

    def test_slice_under_ci_budget(self):
        doc = json.loads(SLICE.read_text(encoding="utf-8"))
        r = nv_smt.check(Model(doc), timeout_s=10)
        self.assertEqual(r.get("softlock"), False, r)

    def test_branch_scaling_agrees(self):
        for k in (2, 3):
            for lock in (False, True):
                m = Model(nv_mutate.branch_graph(k, lock))
                self.assertEqual(nv_smt.check(m)["softlock"], nv_bfs.check(m)["softlock"], (k, lock))


if __name__ == "__main__":
    unittest.main()
