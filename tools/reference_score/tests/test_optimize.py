from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from refscore.optimize import Axis, search


class SearchTests(unittest.TestCase):
    def simulate(self, phase, objective, start, *, budget=100, patience=5, fill=False):
        observed, restored, records = [], [], []

        def evaluate(values, stage):
            observed.append((stage, values.copy()))
            return {stage: {"score": objective(values)}}

        axis = Axis("x", -5, 5, 1, .025)
        initial = {phase: {"score": objective(start)}}
        result = search(
            [axis], start, initial, evaluate=evaluate, restore=restored.append,
            reached=lambda item: item[phase]["score"] == 100,
            record=lambda result, values, accepted, stage: records.append(accepted),
            budget=budget, patience=patience, phase=phase, fill=fill)
        return result, observed, restored, records

    def test_finds_optimum_and_restores_rejected_probe(self):
        result, observed, restored, records = self.simulate("look", lambda p: 100 - (p["x"] + 2) ** 2, {"x": 0})
        self.assertEqual(result, ({"x": -2}, {"look": {"score": 100}}, 4, 0, "goal"))
        self.assertEqual(restored, [{"x": 0}, {"x": -1}])
        self.assertEqual(records, [False, True, False, True])
        self.assertEqual(len(observed), 4)

    def test_plateau_counts_full_sweeps_and_never_keeps_worse_values(self):
        result, observed, restored, records = self.simulate("look", lambda p: 70 - abs(p["x"]), {"x": 0})
        self.assertEqual(result, ({"x": 0}, {"look": {"score": 70}}, 10, 5, "patience"))
        self.assertEqual(restored, [{"x": 0}] * len(observed))
        self.assertFalse(any(records))

    def test_benchmark_fills_budget_after_goal_but_camera_still_locks(self):
        objective = lambda p: 100 - abs(p["x"] - 1)
        result, observed, _, _ = self.simulate("look", objective, {"x": 0}, budget=99, fill=True)
        self.assertEqual(result[2], 99)
        self.assertEqual(len(observed), 99)
        result, observed, _, _ = self.simulate("camera", objective, {"x": 0}, budget=99, fill=True)
        self.assertEqual(result[-1], "goal")
        self.assertEqual(len(observed), 1)

    def test_invalid_step(self):
        with self.assertRaises(ValueError):
            Axis("x", 0, 1, .1, .2)
        with self.assertRaises(ValueError):
            Axis("x", 1e16, 1e16 + 100, 1, .01)
