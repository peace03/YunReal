#!/usr/bin/env python3
"""Sync YunReal agent skills: INDEX.json, yunreal-expert router table, and .agents/skills mirror.

Source of truth: every directory under .claude/skills/<name>/ containing SKILL.md.
One run regenerates:
  1. skills/INDEX.json (machine-readable skill index for engine & game projects)
  2. .claude/skills/yunreal-expert/SKILL.md routing table (between AUTO-ROUTER markers)
  3. .agents/skills/ byte-for-byte mirror (removing stale mirrored files/folders)

  python -P scripts/skills_sync.py          # write INDEX.json, router table, and mirror
  python -P scripts/skills_sync.py --check  # exit 1 if any generated output differs
"""
from __future__ import annotations

import argparse
import filecmp
import json
import os
import re
import shutil
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SRC = os.path.join(REPO, ".claude", "skills")
DST = os.path.join(REPO, ".agents", "skills")
INDEX_PATH = os.path.join(REPO, "skills", "INDEX.json")
EXPERT_PATH = os.path.join(SRC, "yunreal-expert", "SKILL.md")

STAGES = ("plan", "art", "dev", "qa")
ROUTER_STAGE_RANK = {"plan": 0, "qa": 1, "art": 2, "dev": 3}
ROUTER_START = "<!-- AUTO-ROUTER:START -->"
ROUTER_END = "<!-- AUTO-ROUTER:END -->"


def _parse_inline_list(val: str) -> list[str]:
    inner = val[1:-1].strip()
    if not inner:
        return []
    out: list[str] = []
    cur: list[str] = []
    quote: str | None = None
    for ch in inner:
        if quote:
            if ch == quote:
                quote = None
            else:
                cur.append(ch)
        elif ch in ("'", '"'):
            quote = ch
        elif ch == ",":
            item = "".join(cur).strip()
            if item:
                out.append(item)
            cur = []
        else:
            cur.append(ch)
    item = "".join(cur).strip()
    if item:
        out.append(item)
    return out


def parse_frontmatter(text: str) -> tuple[dict | None, str]:
    """Parse YAML frontmatter (scalars, folded scalars, inline & block lists) using stdlib only."""
    norm = text.replace("\r\n", "\n")
    if not norm.startswith("---\n"):
        return None, norm
    end = norm.find("\n---", 4)
    if end < 0:
        return None, norm
    lines = norm[4:end].splitlines()
    meta: dict[str, object] = {}
    i = 0
    while i < len(lines):
        line = lines[i]
        if not line.strip() or line.lstrip().startswith("#"):
            i += 1
            continue
        m = re.match(r"^([a-zA-Z0-9_-]+):\s*(.*)$", line)
        if not m:
            i += 1
            continue
        key, raw = m.group(1), m.group(2).strip()
        if raw in (">", ">-", "|", "|-"):
            folded: list[str] = []
            i += 1
            while i < len(lines) and (lines[i].startswith(" ") or lines[i].startswith("\t") or not lines[i].strip()):
                folded.append(lines[i].strip())
                i += 1
            joiner = " " if raw.startswith(">") else "\n"
            meta[key] = joiner.join(s for s in folded if s).strip()
            continue
        if raw == "":
            items: list[str] = []
            i += 1
            while i < len(lines) and re.match(r"^\s*-\s+", lines[i]):
                item = re.sub(r"^\s*-\s+", "", lines[i]).strip().strip("\"'")
                items.append(item)
                i += 1
            meta[key] = items
            continue
        if raw.startswith("[") and raw.endswith("]"):
            meta[key] = _parse_inline_list(raw)
        else:
            if len(raw) >= 2 and raw[0] == raw[-1] and raw[0] in ("'", '"'):
                raw = raw[1:-1]
            meta[key] = raw
        i += 1
    body = norm[end + 4:]
    if body.startswith("\n"):
        body = body[1:]
    return meta, body


def discover_skills(root: str = SRC) -> list[dict]:
    """Scan all skill folders under root containing SKILL.md and return parsed metadata entries."""
    entries: list[dict] = []
    if not os.path.isdir(root):
        return entries
    for name in sorted(os.listdir(root)):
        skill_dir = os.path.join(root, name)
        skill_md = os.path.join(skill_dir, "SKILL.md")
        if not os.path.isdir(skill_dir) or not os.path.isfile(skill_md):
            continue
        with open(skill_md, encoding="utf-8") as f:
            meta, _ = parse_frontmatter(f.read())
        meta = meta or {}
        stage = meta.get("stage", [])
        if isinstance(stage, str):
            stage = [stage] if stage else []
        triggers = meta.get("triggers", [])
        if isinstance(triggers, str):
            triggers = [t.strip() for t in triggers.split(",") if t.strip()]
        refs = meta.get("references", [])
        if isinstance(refs, str):
            refs = [refs] if refs else []
        entries.append({
            "name": str(meta.get("name", name)),
            "folder": name,
            "stage": list(stage),
            "summary": str(meta.get("summary", "")).strip(),
            "triggers": list(triggers),
            "references": list(refs),
            "path": f".claude/skills/{name}/SKILL.md",
            "agents_path": f".agents/skills/{name}/SKILL.md",
        })
    return entries


def build_index_json(entries: list[dict]) -> str:
    payload = {
        "schema": "yunreal.skills_index/1",
        "stages": list(STAGES),
        "skills": [
            {
                "name": e["name"],
                "stage": e["stage"],
                "summary": e["summary"],
                "triggers": e["triggers"],
                "references": e["references"],
                "path": e["path"],
                "agents_path": e["agents_path"],
            }
            for e in entries
        ],
    }
    return json.dumps(payload, ensure_ascii=False, indent=2) + "\n"


def _router_sort_key(entry: dict) -> tuple[int, str]:
    stages = entry.get("stage") or []
    rank = min((ROUTER_STAGE_RANK.get(s, 99) for s in stages), default=99)
    return (rank, entry["name"])


def build_router_block(entries: list[dict]) -> str:
    rows = [
        ROUTER_START,
        "| 스킬 | 이럴 때 | 키워드 |",
        "| :--- | :--- | :--- |",
    ]
    domain_entries = [e for e in entries if e["name"] != "yunreal-expert"]
    for e in sorted(domain_entries, key=_router_sort_key):
        summary = e["summary"].replace("|", "/")
        triggers = ", ".join(t.replace("|", "/") for t in e["triggers"])
        rows.append(f"| `{e['name']}` | {summary} | {triggers} |")
    rows.append(ROUTER_END)
    return "\n".join(rows)


def render_expert_md(current_text: str, entries: list[dict]) -> str:
    norm = current_text.replace("\r\n", "\n")
    pattern = re.compile(re.escape(ROUTER_START) + r".*?" + re.escape(ROUTER_END), re.S)
    block = build_router_block(entries)
    if not pattern.search(norm):
        raise ValueError(f"Missing {ROUTER_START} ... {ROUTER_END} markers in yunreal-expert/SKILL.md")
    return pattern.sub(lambda _m: block, norm, count=1)


def skill_tree(root: str) -> dict[str, str]:
    out: dict[str, str] = {}
    if not os.path.isdir(root):
        return out
    for name in sorted(os.listdir(root)):
        skill_dir = os.path.join(root, name)
        if not os.path.isdir(skill_dir) or not os.path.isfile(os.path.join(skill_dir, "SKILL.md")):
            continue
        for d, _, files in os.walk(skill_dir):
            for f in sorted(files):
                p = os.path.join(d, f)
                out[os.path.relpath(p, root).replace("\\", "/")] = p
    return out


def mirror_diff(src_root: str = SRC, dst_root: str = DST) -> tuple[dict[str, str], list[str], list[str]]:
    src = skill_tree(src_root)
    dst: dict[str, str] = {}
    if os.path.isdir(dst_root):
        for name in sorted(os.listdir(dst_root)):
            skill_dir = os.path.join(dst_root, name)
            if not os.path.isdir(skill_dir):
                continue
            for d, _, files in os.walk(skill_dir):
                for f in sorted(files):
                    p = os.path.join(d, f)
                    dst[os.path.relpath(p, dst_root).replace("\\", "/")] = p
    changed = [k for k in src if k not in dst or not filecmp.cmp(src[k], dst[k], shallow=False)]
    stale = [k for k in dst if k not in src]
    return src, changed, stale


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()

    entries = discover_skills(SRC)
    if not entries:
        print("no skills found under .claude/skills/*/SKILL.md")
        return 2

    index_text = build_index_json(entries)
    index_outdated = True
    if os.path.isfile(INDEX_PATH):
        with open(INDEX_PATH, encoding="utf-8") as f:
            index_outdated = f.read().replace("\r\n", "\n") != index_text

    expert_outdated = False
    new_expert_text: str | None = None
    if os.path.isfile(EXPERT_PATH):
        with open(EXPERT_PATH, encoding="utf-8") as f:
            cur_expert = f.read().replace("\r\n", "\n")
        new_expert_text = render_expert_md(cur_expert, entries)
        expert_outdated = new_expert_text != cur_expert

    if a.check:
        src, changed, stale = mirror_diff(SRC, DST)
        if index_outdated:
            print("out of date: skills/INDEX.json")
        if expert_outdated:
            print("out of date: .claude/skills/yunreal-expert/SKILL.md (router table)")
        for k in changed:
            print(f"out of date: .agents/skills/{k}")
        for k in stale:
            print(f"stale: .agents/skills/{k}")
        print(
            f"skills sync: {len(entries)} skills, index={'stale' if index_outdated else 'ok'}, "
            f"router={'stale' if expert_outdated else 'ok'}, "
            f"mirror={len(src)} files ({len(changed)} changed, {len(stale)} stale)"
        )
        return 1 if (index_outdated or expert_outdated or changed or stale) else 0

    if index_outdated:
        os.makedirs(os.path.dirname(INDEX_PATH), exist_ok=True)
        with open(INDEX_PATH, "w", encoding="utf-8", newline="\n") as f:
            f.write(index_text)

    if expert_outdated and new_expert_text is not None:
        with open(EXPERT_PATH, "w", encoding="utf-8", newline="\n") as f:
            f.write(new_expert_text)

    src, changed, stale = mirror_diff(SRC, DST)
    for k in changed:
        dst_file = os.path.join(DST, k)
        os.makedirs(os.path.dirname(dst_file), exist_ok=True)
        shutil.copyfile(src[k], dst_file)
    for k in stale:
        os.remove(os.path.join(DST, k))
    if os.path.isdir(DST):
        for name in sorted(os.listdir(DST)):
            p = os.path.join(DST, name)
            if os.path.isdir(p) and not any(fs for _, _, fs in os.walk(p)):
                shutil.rmtree(p)

    print(
        f"skills sync: {len(entries)} skills, index={'written' if index_outdated else 'unchanged'}, "
        f"router={'written' if expert_outdated else 'unchanged'}, "
        f"mirror={len(src)} files ({len(changed)} written, {len(stale)} removed)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
