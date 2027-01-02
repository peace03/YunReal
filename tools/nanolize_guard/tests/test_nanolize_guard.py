#!/usr/bin/env python3
# Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Modified for YunReal: unit tests for tools/nanolize_guard modules.

"""Unit tests for tools/nanolize_guard (baseline_guard, assertion_feedback, author_selfcheck)."""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

GUARD_DIR = Path(__file__).resolve().parents[1]
if str(GUARD_DIR) not in sys.path:
    sys.path.insert(0, str(GUARD_DIR))

import assertion_feedback  # noqa: E402
import author_selfcheck  # noqa: E402
import baseline_guard  # noqa: E402


class TestBaselineGuard(unittest.TestCase):
    def test_pass_and_regression_fail(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            cfg = root / "budget.json"
            cfg.write_text('{"scene": "d12"}\n', encoding="utf-8")

            base_metrics = root / "base.json"
            base_metrics.write_text(json.dumps({
                "scene": "d12",
                "p50_ms": 11.4,
                "p99_ms": 14.2,
                "validation_errors": 0,
                "total_score": 92.0,
            }), encoding="utf-8")

            snap = root / "baseline.json"
            rc = baseline_guard.main([
                "snapshot", "--metrics", str(base_metrics), "--out", str(snap),
                "--input", str(cfg),
            ])
            self.assertEqual(rc, 0)

            # Case 1: equal or improved -> pass (exit 0)
            good = root / "good.json"
            good.write_text(json.dumps({
                "scene": "d12",
                "p50_ms": 11.1,
                "p99_ms": 14.2,
                "validation_errors": 0,
                "total_score": 93.5,
            }), encoding="utf-8")
            rc_good = baseline_guard.main([
                "check", "--baseline", str(snap), "--current", str(good),
                "--input", str(cfg), "--require-unchanged-inputs",
            ])
            self.assertEqual(rc_good, 0)

            # Case 2: regressed p99_ms & total_score -> fail (exit 1)
            bad = root / "bad.json"
            bad.write_text(json.dumps({
                "scene": "d12",
                "p50_ms": 11.4,
                "p99_ms": 16.8,
                "validation_errors": 0,
                "total_score": 85.0,
            }), encoding="utf-8")
            rc_bad = baseline_guard.main([
                "check", "--baseline", str(snap), "--current", str(bad),
                "--input", str(cfg), "--require-unchanged-inputs",
            ])
            self.assertEqual(rc_bad, 1)

            # Case 3: input file mutated -> fingerprint check fails (exit 1)
            cfg.write_text('{"scene": "d12", "changed": true}\n', encoding="utf-8")
            rc_fp = baseline_guard.main([
                "check", "--baseline", str(snap), "--current", str(good),
                "--input", str(cfg), "--require-unchanged-inputs",
            ])
            self.assertEqual(rc_fp, 1)

    def test_tolerance_and_missing_metric(self) -> None:
        base = {"metrics": {"p99_ms": 10.0, "score": 90.0}, "fingerprint": {"complete": True, "files": {}}}
        res_tol = baseline_guard.compare_baseline(base, {"p99_ms": 10.15, "score": 89.5}, rel_tol=0.02)
        self.assertTrue(res_tol["ok"])

        res_miss = baseline_guard.compare_baseline(base, {"p99_ms": 10.0})
        self.assertFalse(res_miss["ok"])
        self.assertEqual(res_miss["missing_metrics"], ["score"])


class TestAssertionFeedback(unittest.TestCase):
    def test_bounds_and_sanitization(self) -> None:
        fake_path = "C:" + "\\" + "Users" + "\\" + "alice" + "\\" + "proj" + "\\" + "a.py"
        lines = []
        for i in range(7):
            lines.append(f"\x1b[31mE       AssertionError: assert {i} == {i + 1} at 0x7f3a2c1d9e50 in {fake_path}\x1b[0m")
            lines.append(f"E       - expected {i + 1}")
            lines.append(f"E       + actual {i}")
        log = "\n".join(lines)
        summary = assertion_feedback.extract_assertions(log, max_cases=5)
        self.assertEqual(len(summary["cases"]), 5)
        self.assertEqual(summary["omitted_cases"], 2)
        first = summary["cases"][0]["comparison"]
        self.assertNotIn("\x1b[", first)
        self.assertNotIn("0x7f3a2c1d9e50", first)
        self.assertIn("0x...", first)
        self.assertIn("<path>", first)
        self.assertNotIn("alice", first)

    def test_from_difference_long_strings(self) -> None:
        prefix = "A" * 120
        a, b = assertion_feedback.from_difference(prefix + "foo_bar", prefix + "baz_qux", limit=80)
        self.assertLessEqual(len(a), 80)
        self.assertLessEqual(len(b), 80)
        self.assertIn("foo_bar", a)
        self.assertIn("baz_qux", b)

    def test_catch2_and_unittest_extraction(self) -> None:
        log = (
            "AssertionError: 3 != 4\n"
            "  with expansion:\n"
            "  12 == 15\n"
        )
        summary = assertion_feedback.extract_assertions(log)
        self.assertEqual(len(summary["cases"]), 2)
        self.assertEqual(summary["cases"][0]["runner"], "unittest")
        self.assertEqual(summary["cases"][1]["runner"], "catch2")


class TestAuthorSelfcheck(unittest.TestCase):
    def test_clean_syntax_undelivered_overlong_and_hygiene(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            clean = root / "ok.py"
            clean.write_text("def add(a: int, b: int) -> int:\n    return a + b\n", encoding="utf-8")
            res_ok = author_selfcheck.run_selfcheck([str(clean)], root=root)
            self.assertTrue(res_ok["ok"])
            self.assertEqual(res_ok["warnings"]["overlong_lines"], [])

            bad_syn = root / "bad.py"
            bad_syn.write_text("def broken(:\n    pass\n", encoding="utf-8")
            res_syn = author_selfcheck.run_selfcheck([str(bad_syn)], root=root)
            self.assertFalse(res_syn["ok"])
            self.assertEqual(len(res_syn["syntax_errors"]), 1)

            undeliv = root / "build" / "gen.py"
            undeliv.parent.mkdir(parents=True)
            undeliv.write_text("x = 1\n", encoding="utf-8")
            res_und = author_selfcheck.run_selfcheck([str(undeliv)], root=root)
            self.assertFalse(res_und["ok"])
            self.assertEqual(len(res_und["undelivered_files"]), 1)

            long_py = root / "long.py"
            long_py.write_text("x = " + " + ".join(["1"] * 80) + "\n", encoding="utf-8")
            res_long = author_selfcheck.run_selfcheck([str(long_py)], root=root, line_limit=200)
            self.assertTrue(res_long["ok"])
            self.assertEqual(len(res_long["warnings"]["overlong_lines"]), 1)

            # Hygiene: synthetic secret pattern (assembled so test source itself is clean)
            sec_file = root / "leak.txt"
            sec_file.write_text("token = " + "ghp_" + "A" * 24 + "\n", encoding="utf-8")
            res_sec = author_selfcheck.run_selfcheck([str(sec_file)], root=root)
            self.assertFalse(res_sec["ok"])
            self.assertEqual(len(res_sec["secret_hits"]), 1)


if __name__ == "__main__":
    unittest.main()
