#!/usr/bin/env python3
"""Gate a design-slop audit report (JSON). It checks the report, it does not look at any screen.

  python -P tools/design_audit/slop_gate.py <audit.json>

Exit code: 0 = pass, 1 = open P0/P1 findings, 2 = unreadable or malformed report.
Method adapted from MengTo/Skills `audit-ai-design-slop` (MIT, see LICENSE).
"""
from __future__ import annotations

import json
import sys

PRIORITIES = ("P0", "P1", "P2", "P3")
CLASSES = ("defect", "slop")
STATUSES = ("open", "fixed", "accepted")
TEXT_FIELDS = ("pattern", "evidence", "harm", "fix")


def _has_score(node) -> bool:
    if isinstance(node, dict):
        return any("score" in str(k).lower() or _has_score(v) for k, v in node.items())
    return isinstance(node, list) and any(_has_score(v) for v in node)


def _filled(value) -> bool:
    return isinstance(value, str) and bool(value.strip())


def check(report) -> tuple[list[str], list[str]]:
    """Returns (format errors, open blocking findings)."""
    if not isinstance(report, dict):
        return ["report must be a JSON object"], []
    errors: list[str] = []
    blocking: list[str] = []
    if _has_score(report):
        errors.append("numeric slop scores are not allowed (remove 'score' keys)")
    scope = report.get("scope")
    if not isinstance(scope, list) or not scope or not all(_filled(s) for s in scope):
        errors.append("scope: list what was actually inspected (screen, state, viewport)")
    findings = report.get("findings")
    if not isinstance(findings, list):
        return errors + ["findings: must be a list (may be empty)"], []
    for i, f in enumerate(findings):
        where = f"findings[{i}]"
        if not isinstance(f, dict):
            errors.append(f"{where}: must be an object")
            continue
        status = f.get("status", "open")
        if f.get("priority") not in PRIORITIES:
            errors.append(f"{where}.priority: one of {'/'.join(PRIORITIES)}")
        if f.get("class") not in CLASSES:
            errors.append(f"{where}.class: one of {'/'.join(CLASSES)}")
        if status not in STATUSES:
            errors.append(f"{where}.status: one of {'/'.join(STATUSES)}")
        errors += [f"{where}.{k}: required text" for k in TEXT_FIELDS if not _filled(f.get(k))]
        if status == "accepted" and f.get("priority") in ("P0", "P1"):
            errors.append(f"{where}: P0/P1 cannot be 'accepted', only fixed")
        if status == "open" and f.get("priority") in ("P0", "P1"):
            blocking.append(f"{f['priority']} {f.get('pattern', '')}")
    return errors, blocking


def main(argv: list[str]) -> int:
    if len(argv) != 1:
        print(__doc__)
        return 2
    try:
        with open(argv[0], encoding="utf-8-sig") as fh:
            report = json.load(fh)
    except (OSError, ValueError) as exc:
        print(f"ERROR cannot read report: {type(exc).__name__}")
        return 2
    errors, blocking = check(report)
    for e in errors:
        print(f"ERROR {e}")
    for b in blocking:
        print(f"OPEN {b}")
    if errors:
        print("RESULT invalid")
        return 2
    print("RESULT fail" if blocking else "RESULT pass")
    return 1 if blocking else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
