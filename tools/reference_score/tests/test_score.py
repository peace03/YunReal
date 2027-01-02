import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools/reference_score/score.py"
GATE = ROOT / "scripts/ref_score_capture.py"


def make_fixture(path):
    for name, left, right, color in (("ref", 129, 165, "#c02020"),
                                    ("before", 135, 159, "#9e362a"),
                                    ("after", 130, 166, "#be2020")):
        image = Image.new("RGB", (192, 144), "#eeeeee")
        draw = ImageDraw.Draw(image)
        draw.ellipse((18, 27, 125, 120), fill="#234a95")
        draw.rectangle((left, 45, right, 88), fill=color)
        image.save(path / f"{name}.png")
    with Image.open(path / "ref.png") as image:
        shifted = Image.new("RGB", image.size, "#eeeeee")
        shifted.paste(image.resize((212, 159), Image.Resampling.LANCZOS), (5, -5))
        shifted.save(path / "shifted.png")
    regions = {"ref": "ref.png", "areas": [
        {"name": "handle", "points": [[125, 40], [185, 40], [185, 95], [125, 95]],
         "part": ["#c02020"], "other": ["#eeeeee", "#234a95"]},
    ]}
    (path / "areas.json").write_text(json.dumps(regions), encoding="utf-8")


class ScoreTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name)
        make_fixture(self.path)
        self.out = self.path / "gate"

    def run_cli(self, script, *args, expected=0):
        run = subprocess.run([sys.executable, "-X", "utf8", "-B", str(script), *args],
                             cwd=self.path, capture_output=True, encoding="utf-8")
        self.assertEqual(run.returncode, expected, run.stdout + run.stderr)

    def gate(self, *args, expected=0):
        self.run_cli(GATE, "--out", str(self.out), *args, expected=expected)
        return json.loads((self.out / "gate.json").read_text(encoding="utf-8"))

    def test_score_cli_identical_image(self):
        self.run_cli(TOOL, "ref.png", "ref.png", "--strict")
        scores = json.loads((self.path / "result/scores.json").read_text(encoding="utf-8"))
        for row in scores["rows"]:
            self.assertEqual(row["color"], 100)
            self.assertIn(row["shape"], (None, 100))
        self.assertFalse(scores["shifts"][0]["off"])

    def test_camera_first(self):
        result = self.gate("--reference", "areas.json", "--image", "shifted.png", expected=1)
        self.assertEqual(result["status"], "camera")
        self.assertTrue(result["camera"]["off"])
        self.assertGreater(result["camera"]["scale"], 1.05)
        self.assertFalse((self.out / "score/history.json").exists())

    def test_regression_and_restore(self):
        work = self.path / "scene.json"
        args = ("--reference", "areas.json", "--file", str(work))
        work.write_text("before", encoding="utf-8")
        before = self.gate(*args, "--image", "before.png", expected=1)
        self.assertEqual(before["status"], "fail", before)
        work.write_text("after", encoding="utf-8")
        after = self.gate(*args, "--image", "after.png")
        self.assertLess(before["score"], after["score"])
        self.assertEqual(after["self_check_score"], 100)
        self.assertGreater(after["parts"][0]["edge_error_px"]["left"], 0)
        for i in range(5):
            work.write_text("rejected", encoding="utf-8")
            failed = self.gate(*args, "--image", "before.png", expected=1)
            self.assertEqual(failed["needs_human"], i == 4)
            self.assertEqual(work.read_text(encoding="utf-8"), "after")
        backup = Path(failed["rollback"]["rejected_backup"]) / "1_scene.json"
        self.assertEqual(backup.read_text(encoding="utf-8"), "rejected")
        work.write_text("manual", encoding="utf-8")
        self.gate(*args, "--image", "before.png", "--manual-back", expected=1)
        self.assertEqual(work.read_text(encoding="utf-8"), "manual")
        self.run_cli(GATE, "--out", str(self.out), "--back", "--file", str(work))
        self.assertEqual(work.read_text(encoding="utf-8"), "after")


if __name__ == "__main__":
    unittest.main()
