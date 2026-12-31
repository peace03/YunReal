#!/usr/bin/env python3
"""Mirror the YunReal agent skills (item 215, Phase E5).

Source of truth: .claude/skills/ yunreal-* plus the SHARED skills (Claude Code). Mirror: .agents/skills/ (other agents
that read the shared .agents/skills layout). Files are copied byte for byte; stale mirror skills are removed.

  python -P scripts/skills_sync.py          # write the mirror
  python -P scripts/skills_sync.py --check  # exit 1 when the mirror differs (CI / pre-commit)
"""
from __future__ import annotations

import argparse
import filecmp
import os
import shutil
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SRC = os.path.join(REPO, ".claude", "skills")
DST = os.path.join(REPO, ".agents", "skills")
PREFIX = "yunreal-"
SHARED = ("game-fun-mechanics", "story-narrative-spec", "ui-layout-spec")


def mirrored(name):
    return name.startswith(PREFIX) or name in SHARED


def tree(root):
    out = {}
    if not os.path.isdir(root):
        return out
    for name in sorted(os.listdir(root)):
        if not mirrored(name) or not os.path.isdir(os.path.join(root, name)):
            continue
        for d, _, files in os.walk(os.path.join(root, name)):
            for f in files:
                p = os.path.join(d, f)
                out[os.path.relpath(p, root).replace("\\", "/")] = p
    return out


def diff():
    src, dst = tree(SRC), tree(DST)
    changed = [k for k in src if k not in dst or not filecmp.cmp(src[k], dst[k], shallow=False)]
    stale = [k for k in dst if k not in src]
    return src, changed, stale


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    src, changed, stale = diff()
    if not src:
        print("no skills under .claude/skills/yunreal-*")
        return 2
    if a.check:
        for k in changed:
            print(f"out of date: .agents/skills/{k}")
        for k in stale:
            print(f"stale: .agents/skills/{k}")
        print(f"skills mirror: {len(src)} files, {len(changed)} changed, {len(stale)} stale")
        return 1 if changed or stale else 0
    for k in changed:
        os.makedirs(os.path.dirname(os.path.join(DST, k)), exist_ok=True)
        shutil.copyfile(src[k], os.path.join(DST, k))
    for k in stale:
        os.remove(os.path.join(DST, k))
    for name in os.listdir(DST) if os.path.isdir(DST) else []:
        p = os.path.join(DST, name)
        if mirrored(name) and os.path.isdir(p) and not any(fs for _, _, fs in os.walk(p)):
            shutil.rmtree(p)
    print(f"skills mirror: {len(src)} files, {len(changed)} written, {len(stale)} removed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
