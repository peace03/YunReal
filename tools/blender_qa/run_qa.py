#!/usr/bin/env python3
"""Headless runner for tools/blender_qa/ scripts (Asset Conditioner & Character pre-check).

Runs a selected QA script inside Blender with ``--background --factory-startup
--python-exit-code 1`` and parses the single ``@@JSON@@{...}`` result line.

Usage:
  python -P tools/blender_qa/run_qa.py --tool qa_check --blend asset.blend -- --profile game
  python -P tools/blender_qa/run_qa.py --list
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

MARK = "@@JSON@@"
QA_DIR = Path(__file__).resolve().parent
TOOLS = (
    "qa_check",
    "review_shots",
    "make_lods",
    "mesh_stats",
    "texel_density",
    "uv_pack",
    "rig_check",
    "stress_poses",
    "loop_check",
    "retarget",
)


def find_blender(explicit: str | None = None) -> str | None:
    """Locate Blender executable from explicit path, env, PATH, or standard install dirs."""
    candidates: list[str] = []
    if explicit:
        candidates.append(explicit)
    env_bin = os.environ.get("BLENDER_BIN")
    if env_bin:
        candidates.append(env_bin)
    on_path = shutil.which("blender")
    if on_path:
        candidates.append(on_path)
    if sys.platform == "win32":
        base = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Blender Foundation"
        if base.is_dir():
            for d in sorted(base.iterdir(), reverse=True):
                exe = d / "blender.exe"
                if exe.is_file():
                    candidates.append(str(exe))
    for c in candidates:
        if c and Path(c).is_file():
            return str(Path(c))
    return None


def parse_marked_json(stdout: str) -> dict | None:
    """Extract the last ``@@JSON@@{...}`` payload from Blender stdout."""
    for line in reversed(stdout.splitlines()):
        idx = line.find(MARK)
        if idx >= 0:
            return json.loads(line[idx + len(MARK):])
    return None


def build_command(
    blender_bin: str,
    tool: str,
    blend_path: str | None = None,
    tool_args: list[str] | None = None,
) -> list[str]:
    """Build a headless Blender command line for one QA tool."""
    if tool not in TOOLS:
        raise ValueError(f"unknown tool {tool!r}; expected one of {', '.join(TOOLS)}")
    script = QA_DIR / f"{tool}.py"
    if not script.is_file():
        raise FileNotFoundError(f"missing script: {script}")
    cmd = [blender_bin, "--background", "--factory-startup", "--python-exit-code", "1"]
    if blend_path:
        cmd.append(blend_path)
    cmd += ["--python", str(script)]
    if tool_args:
        cmd += ["--", *tool_args]
    return cmd


def run_tool(
    tool: str,
    blend_path: str | None = None,
    tool_args: list[str] | None = None,
    blender_bin: str | None = None,
    timeout_s: int = 300,
) -> tuple[int, dict | None, str, str]:
    """Execute one Blender QA tool headlessly and return (returncode, json_data, stdout, stderr)."""
    exe = find_blender(blender_bin)
    if not exe:
        raise FileNotFoundError("Blender executable not found (pass --blender or set BLENDER_BIN)")
    cmd = build_command(exe, tool, blend_path=blend_path, tool_args=tool_args)
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout_s, check=False)
    return proc.returncode, parse_marked_json(proc.stdout), proc.stdout, proc.stderr


def main(argv: list[str] | None = None) -> int:
    raw = list(sys.argv[1:] if argv is None else argv)
    if "--" in raw:
        split = raw.index("--")
        own_args, tool_args = raw[:split], raw[split + 1:]
    else:
        own_args, tool_args = raw, []

    ap = argparse.ArgumentParser(description="Run a tools/blender_qa script in headless Blender.")
    ap.add_argument("--list", action="store_true", help="list available QA tool names")
    ap.add_argument("--tool", choices=TOOLS, help="QA script name without .py")
    ap.add_argument("--blend", default=None, help="input .blend file")
    ap.add_argument("--blender", default=None, help="explicit path to blender executable")
    ap.add_argument("--require-pass", action="store_true", help="exit 3 if JSON report has pass=false")
    ap.add_argument("--timeout", type=int, default=300, help="timeout in seconds")
    args = ap.parse_args(own_args)

    if args.list:
        print(json.dumps({"tools": list(TOOLS)}, ensure_ascii=False))
        return 0
    if not args.tool:
        ap.error("--tool is required unless --list is passed")

    rc, data, stdout, stderr = run_tool(
        args.tool,
        blend_path=args.blend,
        tool_args=tool_args,
        blender_bin=args.blender,
        timeout_s=args.timeout,
    )
    if data is not None:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        if stdout.strip():
            print(stdout.strip())
        if stderr.strip():
            print(stderr.strip(), file=sys.stderr)
    if rc != 0:
        return rc
    if args.require_pass and isinstance(data, dict) and data.get("pass") is False:
        return 3
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
