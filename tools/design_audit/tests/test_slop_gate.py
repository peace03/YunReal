import json
import pathlib
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

import slop_gate  # noqa: E402


def load(name):
    return json.loads((ROOT / "examples" / name).read_text(encoding="utf-8"))


class SlopGateTest(unittest.TestCase):
    def test_pass_and_fail_examples(self):
        self.assertEqual(slop_gate.main([str(ROOT / "examples" / "pass.json")]), 0)
        self.assertEqual(slop_gate.main([str(ROOT / "examples" / "fail.json")]), 1)

    def test_score_missing_evidence_and_accepted_p1_are_invalid(self):
        scored = load("pass.json")
        scored["slop_score"] = 3
        no_evidence = load("pass.json")
        no_evidence["findings"][0]["evidence"] = " "
        accepted = load("fail.json")
        accepted["findings"][0]["status"] = "accepted"
        for report in (scored, no_evidence, accepted, {"findings": []}, []):
            self.assertTrue(slop_gate.check(report)[0], report)

    def test_missing_file(self):
        self.assertEqual(slop_gate.main([str(ROOT / "examples" / "none.json")]), 2)


if __name__ == "__main__":
    unittest.main()
