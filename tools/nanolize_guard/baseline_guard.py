#!/usr/bin/env python3
# Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Modified for YunReal: adapted baseline fingerprinting and regression guard
# from NVlabs/nanolize (nanolize/baseline_guard.py, commit 7971439b) to guard
# YunReal gate/metric JSON outputs without external runtime dependencies.

"""Baseline fingerprint and metric regression guard for YunReal workers.

Captures a baseline JSON with SHA-256 fingerprints of tracked input files and
numeric metrics (including perf_gate_summary.json and quality_gate reports),
then fails with exit code 1 when any guarded metric regresses beyond tolerance
or when a required fingerprint is incomplete or changed.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys
from pathlib import Path
from typing import Any

LOWER_IS_BETTER_KEYS = frozenset({
    "p50_ms", "p95_ms", "p99_ms", "max_ms", "p99_over_p50", "hitch_pct",
    "heap_allocs_p50", "heap_allocs_p99", "heap_allocs_max", "heap_bytes_p99",
    "pipelines_steady", "pipelines", "pipeline_create_ms",
    "validation_errors", "errors", "warnings", "failures", "defects", "findings",
})

HIGHER_IS_BETTER_KEYS = frozenset({
    "score", "total_score", "pass_rate", "fps", "ref_score", "passed",
})

MAX_HASH_BYTES = 16 * 1024 * 1024


def _sha256_file(path: Path) -> dict[str, Any]:
    """Hash a single regular file without following symlinks outside the tree."""
    try:
        if path.is_symlink():
            return {"status": "unavailable", "reason": "unfollowed_symlink"}
        if not path.is_file():
            return {"status": "unavailable", "reason": "missing_file"}
        size = path.stat().st_size
        if size > MAX_HASH_BYTES:
            return {"status": "unavailable", "reason": "file_too_large", "bytes": size}
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        return {"status": "ok", "sha256": digest, "bytes": size}
    except OSError as exc:
        return {"status": "unavailable", "reason": type(exc).__name__}


def fingerprint_files(paths: list[str], root: Path | None = None) -> dict[str, Any]:
    """Build a deterministic SHA-256 fingerprint record for input files."""
    base = (root or Path.cwd()).resolve()
    entries: dict[str, Any] = {}
    unmeasured: list[dict[str, str]] = []
    for raw in sorted(set(paths)):
        p = Path(raw)
        resolved = p if p.is_absolute() else (base / p)
        try:
            label = resolved.resolve().relative_to(base).as_posix()
        except ValueError:
            label = p.as_posix()
        info = _sha256_file(resolved)
        entries[label] = info
        if info.get("status") != "ok":
            unmeasured.append({"name": label, "reason": str(info.get("reason", "unreadable"))})
    return {
        "schema_version": 1,
        "files": entries,
        "unmeasured": unmeasured,
        "complete": len(unmeasured) == 0,
    }


def extract_metrics(data: Any, prefix: str = "") -> dict[str, float]:
    """Flatten numeric metrics from a JSON object (supports perf_gate / quality_gate)."""
    out: dict[str, float] = {}
    if isinstance(data, dict):
        for key, val in sorted(data.items()):
            full = f"{prefix}.{key}" if prefix else str(key)
            if isinstance(val, bool):
                continue
            if isinstance(val, (int, float)) and math.isfinite(val):
                out[full] = float(val)
            elif isinstance(val, (dict, list)):
                out.update(extract_metrics(val, full))
    elif isinstance(data, list):
        for idx, item in enumerate(data):
            if isinstance(item, dict):
                tag = str(item.get("name") or item.get("scene") or item.get("id") or idx)
                out.update(extract_metrics(item, f"{prefix}[{tag}]" if prefix else f"[{tag}]"))
    return out


def _metric_direction(key: str, lower: set[str], higher: set[str]) -> str | None:
    leaf = key.rsplit(".", 1)[-1]
    if key in lower or leaf in lower:
        return "lower"
    if key in higher or leaf in higher:
        return "higher"
    if leaf in LOWER_IS_BETTER_KEYS or leaf.endswith("_ms") or leaf.endswith("_errors"):
        return "lower"
    if leaf in HIGHER_IS_BETTER_KEYS or leaf.endswith("_score"):
        return "higher"
    return None


def compare_baseline(
    baseline: dict[str, Any],
    current_metrics: dict[str, float],
    *,
    current_fingerprint: dict[str, Any] | None = None,
    require_unchanged_inputs: bool = False,
    lower_keys: set[str] | None = None,
    higher_keys: set[str] | None = None,
    rel_tol: float = 0.0,
    abs_tol: float = 0.0,
) -> dict[str, Any]:
    """Compare current metrics and optional fingerprint against a saved baseline."""
    lower = set(lower_keys or ())
    higher = set(higher_keys or ())
    base_metrics: dict[str, float] = {
        k: float(v) for k, v in (baseline.get("metrics") or {}).items()
        if isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)
    }

    regressions: list[dict[str, Any]] = []
    improvements: list[dict[str, Any]] = []
    missing: list[str] = []
    fingerprint_issues: list[str] = []

    if require_unchanged_inputs:
        base_fp = baseline.get("fingerprint") or {}
        if not base_fp.get("complete", False):
            fingerprint_issues.append("baseline fingerprint is incomplete")
        if current_fingerprint is None:
            fingerprint_issues.append("current fingerprint missing")
        else:
            if not current_fingerprint.get("complete", False):
                fingerprint_issues.append("current fingerprint is incomplete")
            if base_fp.get("files") != current_fingerprint.get("files"):
                base_files = base_fp.get("files") or {}
                curr_files = current_fingerprint.get("files") or {}
                changed = sorted(k for k in set(base_files) | set(curr_files)
                                 if base_files.get(k) != curr_files.get(k))
                fingerprint_issues.append("inputs changed: " + ", ".join(changed))

    checked = 0
    for key, base_val in sorted(base_metrics.items()):
        direction = _metric_direction(key, lower, higher)
        if direction is None:
            continue
        if key not in current_metrics:
            missing.append(key)
            continue
        checked += 1
        curr_val = current_metrics[key]
        delta = curr_val - base_val
        margin = max(abs_tol, abs(base_val) * rel_tol)
        if direction == "lower":
            if curr_val > base_val + margin:
                regressions.append({
                    "metric": key, "direction": direction,
                    "baseline": base_val, "current": curr_val, "delta": round(delta, 6),
                })
            elif curr_val < base_val - margin:
                improvements.append({
                    "metric": key, "direction": direction,
                    "baseline": base_val, "current": curr_val, "delta": round(delta, 6),
                })
        else:
            if curr_val < base_val - margin:
                regressions.append({
                    "metric": key, "direction": direction,
                    "baseline": base_val, "current": curr_val, "delta": round(delta, 6),
                })
            elif curr_val > base_val + margin:
                improvements.append({
                    "metric": key, "direction": direction,
                    "baseline": base_val, "current": curr_val, "delta": round(delta, 6),
                })

    ok = not regressions and not missing and not fingerprint_issues
    return {
        "ok": ok,
        "checked_metrics": checked,
        "regressions": regressions,
        "improvements": improvements,
        "missing_metrics": missing,
        "fingerprint_issues": fingerprint_issues,
    }


def _load_json(path: Path) -> Any:
    return json.loads(path.read_text(encoding="utf-8-sig"))


def _write_json_atomic(path: Path, payload: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="YunReal baseline fingerprint & regression guard")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_snap = sub.add_parser("snapshot", help="Create a baseline JSON from metrics and input files")
    p_snap.add_argument("--metrics", required=True, help="Path to metrics/gate JSON file")
    p_snap.add_argument("--out", required=True, help="Output baseline JSON path")
    p_snap.add_argument("--input", action="append", default=[], help="Tracked input file to fingerprint")

    p_chk = sub.add_parser("check", help="Compare current metrics against a saved baseline JSON")
    p_chk.add_argument("--baseline", required=True, help="Saved baseline JSON path")
    p_chk.add_argument("--current", required=True, help="Current metrics/gate JSON path")
    p_chk.add_argument("--input", action="append", default=[], help="Input files to re-fingerprint")
    p_chk.add_argument("--require-unchanged-inputs", action="store_true",
                       help="Fail if fingerprinted input files changed or are incomplete")
    p_chk.add_argument("--lower", action="append", default=[], help="Extra lower-is-better metric key")
    p_chk.add_argument("--higher", action="append", default=[], help="Extra higher-is-better metric key")
    p_chk.add_argument("--rel-tol", type=float, default=0.0, help="Relative tolerance (e.g. 0.02 for 2%)")
    p_chk.add_argument("--abs-tol", type=float, default=0.0, help="Absolute tolerance")

    args = parser.parse_args(argv)
    if args.cmd == "snapshot":
        raw = _load_json(Path(args.metrics))
        metrics = extract_metrics(raw)
        fp = fingerprint_files(args.input)
        record = {"schema_version": 1, "metrics": metrics, "fingerprint": fp}
        _write_json_atomic(Path(args.out), record)
        print(json.dumps({"ok": True, "metrics_count": len(metrics), "fingerprint_complete": fp["complete"]}))
        return 0

    baseline = _load_json(Path(args.baseline))
    current = extract_metrics(_load_json(Path(args.current)))
    curr_fp = fingerprint_files(args.input) if args.input or args.require_unchanged_inputs else None
    result = compare_baseline(
        baseline,
        current,
        current_fingerprint=curr_fp,
        require_unchanged_inputs=args.require_unchanged_inputs,
        lower_keys=set(args.lower),
        higher_keys=set(args.higher),
        rel_tol=args.rel_tol,
        abs_tol=args.abs_tol,
    )
    print(json.dumps(result, indent=2, ensure_ascii=False))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
