#!/usr/bin/env python3
# Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Modified for YunReal: adapted bounded assertion extraction and sanitization
# from NVlabs/nanolize (nanolize/assertion_feedback.py, commit 7971439b) for
# token-efficient worker failure summaries across pytest, unittest, and Catch2.

"""Bounded assertion-failure extractor and sanitizer for YunReal workers.

Reduces verbose test logs into compact, deterministic comparison summaries
under strict bounds (MAX_CASES, MAX_LINE, MAX_DETAIL, MAX_DETAIL_LINE), while
stripping ANSI escapes, memory addresses, absolute local paths, and hidden
control characters.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
import unicodedata
from pathlib import Path
from typing import Any

MAX_CASES = 5
MAX_LINE = 300
MAX_DETAIL = 6
MAX_DETAIL_LINE = 200
HEAD = 24
BEFORE = 24

_ANSI = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
_CONTROL = re.compile(r"[\x00-\x08\x0b-\x1f\x7f]")
_ADDRESS = re.compile(r"(?<=\bat )0x[0-9A-Fa-f]{6,}\b")
_ABSOLUTE_PATH = re.compile(r"(?<![\w.~<>-])(?:[A-Za-z]:[\\/]|~[\\/]|/(?:Users|home|tmp|var|etc|opt|mnt|workspace|project))[^\s'\"<>|,;:()\[\]{}]*")
_HIDDEN = frozenset({"Cc", "Cf", "Zl", "Zp", "Cs"})

_PYTEST_ASSERT = re.compile(r"^\s*E\s+(?:AssertionError:\s*|assert\s+)(.+)$")
_UNITTEST_ASSERT = re.compile(r"^\s*AssertionError:\s*(.+)$")
_CATCH2_EXPANSION = re.compile(r"^\s*(?:with expansion:\s*(.*)|(?:REQUIRE|CHECK)\((.+)\))$")
_DIFF_LINE = re.compile(r"^\s*(?:E\s+)?([+-]\s.+)$")


def strip_ansi(text: str) -> str:
    return _ANSI.sub("", str(text or ""))


def _escape_hidden(text: str) -> str:
    if text.isascii() and text.isprintable():
        return text
    out = []
    for ch in text:
        if unicodedata.category(ch) in _HIDDEN and ch not in "\t\n":
            out.append(ch.encode("unicode_escape").decode("ascii"))
        else:
            out.append(ch)
    return "".join(out)


def clean_text(text: str, limit: int | None = MAX_LINE) -> str:
    """Sanitize ANSI, control chars, object addresses, and absolute paths."""
    s = strip_ansi(text)
    s = _CONTROL.sub(" ", s)
    s = _ADDRESS.sub("0x...", s)
    s = _ABSOLUTE_PATH.sub("<path>", s)
    s = _escape_hidden(s).strip()
    if limit is not None and len(s) > limit:
        return s[: max(0, limit - 1)] + "…"
    return s


def from_difference(first: str, second: str, limit: int = MAX_LINE, dots: str = "…") -> tuple[str, str]:
    """Slice two long strings around their first point of divergence."""
    a, b = clean_text(first, None), clean_text(second, None)
    if len(a) <= limit and len(b) <= limit:
        return a, b
    i = 0
    end = min(len(a), len(b))
    while i < end and a[i] == b[i]:
        i += 1
    if i <= HEAD + BEFORE:
        def _cut(t: str) -> str:
            return t if len(t) <= limit else t[: max(0, limit - len(dots))] + dots
        return _cut(a), _cut(b)

    def _window(t: str) -> str:
        prefix = t[:HEAD] + dots
        start = max(HEAD, i - BEFORE)
        budget = max(0, limit - len(prefix))
        body = t[start:]
        if len(body) > budget:
            body = body[: max(0, budget - len(dots))] + dots
        return prefix + body

    return _window(a), _window(b)


def extract_assertions(
    log_text: str,
    *,
    max_cases: int = MAX_CASES,
    max_line: int = MAX_LINE,
    max_detail: int = MAX_DETAIL,
) -> dict[str, Any]:
    """Extract bounded assertion comparison records from pytest/unittest/Catch2 logs."""
    lines = strip_ansi(log_text).splitlines()
    cases: list[dict[str, Any]] = []
    omitted = 0

    idx = 0
    while idx < len(lines):
        line = lines[idx]
        comparison: str | None = None
        kind = ""

        m_py = _PYTEST_ASSERT.match(line)
        m_ut = _UNITTEST_ASSERT.match(line)
        m_c2 = _CATCH2_EXPANSION.match(line)

        if m_py:
            comparison = m_py.group(1)
            kind = "pytest"
        elif m_ut:
            comparison = m_ut.group(1)
            kind = "unittest"
        elif m_c2:
            if m_c2.group(2):
                comparison = m_c2.group(2)
            elif m_c2.group(1):
                comparison = m_c2.group(1)
            elif idx + 1 < len(lines) and lines[idx + 1].strip():
                idx += 1
                comparison = lines[idx].strip()
            kind = "catch2"

        if comparison is not None:
            details: list[str] = []
            j = idx + 1
            while j < len(lines) and len(details) < max_detail:
                nxt = lines[j]
                if _PYTEST_ASSERT.match(nxt) or _UNITTEST_ASSERT.match(nxt) or _CATCH2_EXPANSION.match(nxt):
                    break
                dm = _DIFF_LINE.match(nxt)
                if dm:
                    details.append(clean_text(dm.group(1), MAX_DETAIL_LINE))
                    j += 1
                    continue
                if kind == "pytest" and nxt.lstrip().startswith("E   "):
                    body = nxt.lstrip()[1:].strip()
                    if body.startswith(("+", "-")) and not body.startswith("where "):
                        details.append(clean_text(body, MAX_DETAIL_LINE))
                        j += 1
                        continue
                break

            if len(cases) < max_cases:
                entry: dict[str, Any] = {
                    "runner": kind,
                    "comparison": clean_text(comparison, max_line),
                }
                if details:
                    entry["details"] = details
                cases.append(entry)
            else:
                omitted += 1
            idx = max(idx + 1, j)
            continue

        idx += 1

    return {
        "input_chars": len(log_text),
        "cases": cases,
        "omitted_cases": omitted,
    }


def format_text(summary: dict[str, Any]) -> str:
    """Render compact plain-text feedback suitable for worker repair turns."""
    out: list[str] = []
    for i, item in enumerate(summary.get("cases") or [], 1):
        out.append(f"[{i}] ({item['runner']}) {item['comparison']}")
        for d in item.get("details") or []:
            out.append(f"    {d}")
    if summary.get("omitted_cases"):
        out.append(f"... ({summary['omitted_cases']} more assertion cases omitted)")
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Extract bounded assertion comparisons from test logs")
    parser.add_argument("source", help="Path to log file, or '-' to read stdin")
    parser.add_argument("--format", choices=("json", "text"), default="json")
    parser.add_argument("--max-cases", type=int, default=MAX_CASES)
    parser.add_argument("--max-line", type=int, default=MAX_LINE)
    args = parser.parse_args(argv)

    text = sys.stdin.read() if args.source == "-" else Path(args.source).read_text(encoding="utf-8", errors="replace")
    summary = extract_assertions(text, max_cases=args.max_cases, max_line=args.max_line)
    if args.format == "text":
        print(format_text(summary))
    else:
        print(json.dumps(summary, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
