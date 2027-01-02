#!/usr/bin/env python3
# Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Modified for YunReal: adapted static compile, undelivered-path, and
# overlong-line checks from NVlabs/nanolize (nanolize/author_selfcheck.py,
# commit 7971439b), removing subprocess/tsc/unlink steps and adding public-repo
# hygiene checks for local paths and secret patterns.

"""Static pre-submission self-check for YunReal workers (runs no tests).

Checks Python syntax via ast.parse, flags files placed in undelivered/build
directories, warns on overlong compressed code lines, and detects accidental
local machine paths or secret tokens before committing to a public repository.
"""
from __future__ import annotations

import argparse
import ast
import io
import json
import os
import re
import tokenize
from pathlib import Path
from typing import Any

SKIP_DIRS = frozenset({
    ".git", "__pycache__", ".venv", "venv", ".pytest_cache",
    ".mypy_cache", ".ruff_cache", "node_modules", ".tox", ".nox",
})
UNDELIVERED_DIRS = frozenset({"build", "dist", "target", "vendor", ".next"})
MAX_FILE_BYTES = 2 * 1024 * 1024
DEFAULT_LINE_LIMIT = 200
LISTED_CAP = 100

_LOCAL_PATH_PATTERNS = (
    re.compile(r"(?<![\w])(?:C|D):\\Users\\[^\s\"'`]+", re.IGNORECASE),
    re.compile(r"(?<![\w])(?:C|D):/Users/[^\s\"'`]+", re.IGNORECASE),
    re.compile(r"(?<![\w])/Users/[A-Za-z0-9._-]+/[^\s\"'`]+"),
    re.compile(r"(?<![\w])/home/[A-Za-z0-9._-]+/[^\s\"'`]+"),
)

_SECRET_PATTERNS = (
    ("github_token", re.compile(r"\b(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{20,}\b")),
    ("aws_access_key", re.compile(r"\bAKIA[0-9A-Z]{16}\b")),
    ("openai_like_key", re.compile(r"\bsk-[A-Za-z0-9]{20,}\b")),
    ("private_key_block", re.compile(r"-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE KEY-----")),
)


def _iter_files(targets: list[Path], root: Path) -> list[Path]:
    found: list[Path] = []
    for target in targets:
        if target.is_file():
            found.append(target)
        elif target.is_dir():
            for base, dirs, names in os.walk(target):
                dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
                for name in sorted(names):
                    p = Path(base, name)
                    if not p.is_symlink():
                        found.append(p)
    return found


def check_python_syntax(path: Path) -> str | None:
    """Compile a Python source file statically via ast.parse (never executes code)."""
    try:
        if path.stat().st_size > MAX_FILE_BYTES:
            return None
        source = path.read_text(encoding="utf-8")
        ast.parse(source, filename=str(path))
        return None
    except SyntaxError as exc:
        return f"SyntaxError at line {exc.lineno}: {exc.msg}"
    except (OSError, UnicodeError) as exc:
        return f"{type(exc).__name__}: {exc}"


def check_overlong_lines(path: Path, limit: int = DEFAULT_LINE_LIMIT) -> list[dict[str, Any]]:
    """Find non-string, non-comment code lines longer than ``limit`` characters."""
    if path.suffix.lower() != ".py":
        return []
    try:
        raw = path.read_bytes()
        if len(raw) > MAX_FILE_BYTES:
            return []
        text = raw.decode("utf-8")
    except (OSError, UnicodeError):
        return []

    string_lines: set[int] = set()
    code_lines: set[int] = set()
    ignored = {
        tokenize.INDENT, tokenize.DEDENT, tokenize.NL, tokenize.NEWLINE,
        tokenize.COMMENT, tokenize.ENCODING, tokenize.ENDMARKER,
    }
    string_types = {
        tok for tok in (
            tokenize.STRING,
            getattr(tokenize, "FSTRING_START", None),
            getattr(tokenize, "FSTRING_MIDDLE", None),
            getattr(tokenize, "FSTRING_END", None),
        ) if tok is not None
    }
    try:
        for tok_type, _, (srow, _), (erow, _), _ in tokenize.generate_tokens(io.StringIO(text).readline):
            if tok_type in ignored:
                continue
            if tok_type in string_types:
                string_lines.update(range(srow, erow + 1))
            else:
                code_lines.update(range(srow, erow + 1))
    except (tokenize.TokenError, IndentationError, SyntaxError):
        return []

    hits: list[dict[str, Any]] = []
    for lineno, line in enumerate(text.splitlines(), 1):
        if len(line) > limit and lineno in code_lines and lineno not in string_lines:
            hits.append({"line": lineno, "length": len(line), "limit": limit})
    return hits


def check_hygiene(path: Path) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """Scan UTF-8 text files for accidental local machine paths and secret tokens."""
    if path.suffix.lower() not in {".py", ".md", ".json", ".toml", ".yaml", ".yml", ".ps1", ".txt", ".hpp", ".cpp"}:
        return [], []
    try:
        if path.stat().st_size > MAX_FILE_BYTES:
            return [], []
        text = path.read_text(encoding="utf-8")
    except (OSError, UnicodeError):
        return [], []

    local_paths: list[dict[str, Any]] = []
    secrets: list[dict[str, Any]] = []
    for lineno, line in enumerate(text.splitlines(), 1):
        for pat in _LOCAL_PATH_PATTERNS:
            if pat.search(line):
                local_paths.append({"line": lineno})
                break
        for kind, pat in _SECRET_PATTERNS:
            if pat.search(line):
                secrets.append({"line": lineno, "kind": kind})
                break
    return local_paths, secrets


def run_selfcheck(
    targets: list[str],
    *,
    root: Path | None = None,
    line_limit: int = DEFAULT_LINE_LIMIT,
    check_public_hygiene: bool = True,
) -> dict[str, Any]:
    """Run static worker self-checks over target files or directories."""
    base = (root or Path.cwd()).resolve()
    resolved_targets = [Path(t) if Path(t).is_absolute() else (base / t) for t in targets]
    files = _iter_files(resolved_targets, base)

    syntax_errors: list[dict[str, str]] = []
    undelivered: list[str] = []
    overlong: list[dict[str, Any]] = []
    local_path_hits: list[dict[str, Any]] = []
    secret_hits: list[dict[str, Any]] = []

    for path in files:
        try:
            rel = path.resolve().relative_to(base).as_posix()
        except ValueError:
            rel = path.as_posix()
        parts = rel.split("/")

        if any(part in UNDELIVERED_DIRS for part in parts[:-1]):
            undelivered.append(rel)

        if path.suffix.lower() == ".py":
            err = check_python_syntax(path)
            if err:
                syntax_errors.append({"file": rel, "error": err})
            else:
                for item in check_overlong_lines(path, limit=line_limit):
                    overlong.append({"file": rel, **item})

        if check_public_hygiene:
            lp, sec = check_hygiene(path)
            for item in lp:
                local_path_hits.append({"file": rel, **item})
            for item in sec:
                secret_hits.append({"file": rel, **item})

    ok = not syntax_errors and not undelivered and not secret_hits
    return {
        "ok": ok,
        "files_checked": len(files),
        "syntax_errors": syntax_errors[:LISTED_CAP],
        "undelivered_files": undelivered[:LISTED_CAP],
        "secret_hits": secret_hits[:LISTED_CAP],
        "warnings": {
            "overlong_lines": overlong[:LISTED_CAP],
            "local_paths": local_path_hits[:LISTED_CAP],
        },
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Static pre-submission self-check for YunReal workers")
    parser.add_argument("paths", nargs="+", help="Files or directories to check")
    parser.add_argument("--max-line", type=int, default=DEFAULT_LINE_LIMIT, help="Code line length warning limit")
    parser.add_argument("--no-hygiene", action="store_true", help="Skip public-repo local-path/secret scan")
    parser.add_argument("--strict-warnings", action="store_true", help="Fail with exit 1 on warnings too")
    args = parser.parse_args(argv)

    result = run_selfcheck(
        args.paths,
        line_limit=args.max_line,
        check_public_hygiene=not args.no_hygiene,
    )
    has_warnings = bool(result["warnings"]["overlong_lines"] or result["warnings"]["local_paths"])
    if args.strict_warnings and has_warnings:
        result["ok"] = False

    print(json.dumps(result, indent=2, ensure_ascii=False))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
