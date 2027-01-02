"""Unit tests for tools/blender_qa (pure Python, no bpy/GPU required)."""
from __future__ import annotations

import py_compile
import sys
import unittest
from pathlib import Path

QA_DIR = Path(__file__).resolve().parents[1]
if str(QA_DIR) not in sys.path:
    sys.path.insert(0, str(QA_DIR))

import run_qa  # noqa: E402


class TestBlenderQaTooling(unittest.TestCase):
    def test_all_scripts_exist_and_compile(self) -> None:
        expected = [f"{name}.py" for name in run_qa.TOOLS] + ["_bpyx.py", "run_qa.py"]
        for fname in expected:
            path = QA_DIR / fname
            self.assertTrue(path.is_file(), f"missing {path}")
            py_compile.compile(str(path), doraise=True)

    def test_license_and_source_docs_present(self) -> None:
        self.assertTrue((QA_DIR / "LICENSE").is_file())
        self.assertTrue((QA_DIR / "SOURCE.md").is_file())
        self.assertTrue((QA_DIR / "README.md").is_file())

    def test_parse_marked_json(self) -> None:
        stdout = (
            "Blender 5.2.2\n"
            "Info line\n"
            '@@JSON@@{"ok":true,"pass":true,"errors":[]}\n'
            "Blender quit\n"
        )
        parsed = run_qa.parse_marked_json(stdout)
        self.assertEqual(parsed, {"ok": True, "pass": True, "errors": []})
        self.assertIsNone(run_qa.parse_marked_json("no marker here"))

    def test_build_command(self) -> None:
        cmd = run_qa.build_command(
            "blender",
            "qa_check",
            blend_path="asset.blend",
            tool_args=["--profile", "game"],
        )
        self.assertEqual(cmd[:5], ["blender", "--background", "--factory-startup", "--python-exit-code", "1"])
        self.assertEqual(cmd[5], "asset.blend")
        self.assertEqual(cmd[6], "--python")
        self.assertTrue(cmd[7].endswith("qa_check.py"))
        self.assertEqual(cmd[8:], ["--", "--profile", "game"])

    def test_build_command_rejects_unknown_tool(self) -> None:
        with self.assertRaises(ValueError):
            run_qa.build_command("blender", "not_a_tool")

    def test_no_disallowed_network_or_shell_calls_in_vendored_scripts(self) -> None:
        import ast

        banned_modules = {"urllib", "requests", "http", "socket", "subprocess"}
        banned_attrs = {("os", "system"), ("os", "popen"), ("os", "remove"), ("os", "unlink"), ("shutil", "rmtree")}
        for fname in [f"{name}.py" for name in run_qa.TOOLS] + ["_bpyx.py"]:
            tree = ast.parse((QA_DIR / fname).read_text(encoding="utf-8"), filename=fname)
            for node in ast.walk(tree):
                if isinstance(node, ast.Import):
                    for alias in node.names:
                        top = alias.name.split(".", 1)[0]
                        self.assertNotIn(top, banned_modules, f"disallowed import {alias.name!r} in {fname}")
                elif isinstance(node, ast.ImportFrom) and node.module:
                    top = node.module.split(".", 1)[0]
                    self.assertNotIn(top, banned_modules, f"disallowed import {node.module!r} in {fname}")
                elif isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name):
                    self.assertNotIn((node.value.id, node.attr), banned_attrs,
                                     f"disallowed call {node.value.id}.{node.attr} in {fname}")


if __name__ == "__main__":
    unittest.main()
