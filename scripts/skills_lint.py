#!/usr/bin/env python3
"""Lint the YunReal agent skills (item 215, Phase E5).

Checks every .claude/skills/yunreal-*/SKILL.md:
  - YAML frontmatter with `name` (== folder name, kebab-case, <= 64 chars) and `description` (<= 1024 chars)
  - the body is non-empty, under 400 lines, and has the sections "## 언제" (or the router table) and "## 연계"
  - every MCP tool the body names in backticks (`domain.tool`) is registered by the engine (static scan of
    `.name = "..."`, register_tool("...") and register_hook_tool("...") in engine/ and apps/ sources)
  - every repo path it names in backticks (scripts/..., docs/..., samples/...) exists
  - every skill the router table lists exists, and every domain skill is listed by the router
  - the .agents/skills mirror is up to date (scripts/skills_sync.py --check)

  python -P scripts/skills_lint.py [--json]
Exit code 0 clean, 1 findings.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SKILLS = os.path.join(REPO, ".claude", "skills")
TOOL_DEF = re.compile(r'(?:\.name\s*=\s*|register_hook_tool\(\s*|register_tool\(\s*)"([a-z_]+\.[a-z_]+)"')
TOOL_REF = re.compile(r"`([a-z_]+\.[a-z_]+)(?=[`\s{(])")
PATH_REF = re.compile(r"`((?:scripts|docs|samples|engine|apps|tests)/[^`\s*<>]+?)`")
NOT_TOOLS = {"first_use.pipelines"}  # perf budget keys, not tools
FILE_EXT = (".py", ".json", ".md", ".ps1", ".cpp", ".hpp", ".txt", ".png", ".wav", ".slang", ".cmake")


def engine_tools():
    names = set()
    for top in ("engine", "apps"):
        for d, _, files in os.walk(os.path.join(REPO, top)):
            for f in files:
                if f.endswith((".cpp", ".hpp", ".inl")):
                    with open(os.path.join(d, f), encoding="utf-8", errors="replace") as fh:
                        names.update(TOOL_DEF.findall(fh.read()))
    return names


def frontmatter(text):
    if not text.startswith("---\n"):
        return None, text
    end = text.find("\n---", 4)
    if end < 0:
        return None, text
    meta = {}
    for line in text[4:end].splitlines():
        if ":" in line:
            k, v = line.split(":", 1)
            meta[k.strip()] = v.strip()
    return meta, text[end + 4:]


def lint():
    tools = engine_tools()
    findings, skills = [], {}
    for name in sorted(os.listdir(SKILLS)):
        p = os.path.join(SKILLS, name, "SKILL.md")
        if name.startswith("yunreal-") and os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                skills[name] = f.read()
    used_tools = set()
    for name, text in skills.items():
        def bad(msg, name=name):
            findings.append({"skill": name, "finding": msg})
        meta, body = frontmatter(text)
        if meta is None:
            bad("missing YAML frontmatter")
            continue
        if meta.get("name") != name:
            bad(f"frontmatter name {meta.get('name')!r} != folder {name!r}")
        if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", name) or len(name) > 64:
            bad("name must be kebab-case <= 64 chars")
        desc = meta.get("description", "")
        if not desc or len(desc) > 1024:
            bad(f"description length {len(desc)} (need 1..1024)")
        lines = body.strip().splitlines()
        if not lines or len(lines) >= 400:
            bad(f"body has {len(lines)} lines")
        if "## 연계" not in body and name != "yunreal-expert":
            bad("missing '## 연계' section")
        if "## 언제" not in body and name != "yunreal-expert":
            bad("missing '## 언제' section")
        for t in sorted(set(TOOL_REF.findall(body)) - NOT_TOOLS):
            if t.endswith(FILE_EXT) or t.split(".")[1] in ("json", "py", "md"):
                continue
            used_tools.add(t)
            if t not in tools:
                bad(f"unknown MCP tool `{t}`")
        for path in sorted(set(PATH_REF.findall(body))):
            clean = path.rstrip(".,)").split("#")[0]
            if "<" in clean or "{" in clean:
                continue
            if not os.path.exists(os.path.join(REPO, clean)):
                bad(f"missing path `{clean}`")
    router = skills.get("yunreal-expert", "")
    listed = set(re.findall(r"^\| `(yunreal-[a-z-]+)` \|", router, re.M))
    for s in sorted(listed - set(skills)):
        findings.append({"skill": "yunreal-expert", "finding": f"router lists missing skill {s}"})
    for s in sorted(set(skills) - listed - {"yunreal-expert"}):
        findings.append({"skill": "yunreal-expert", "finding": f"router does not list {s}"})
    sync = subprocess.run([sys.executable, "-P", os.path.join(REPO, "scripts", "skills_sync.py"), "--check"],
                          capture_output=True, text=True)
    if sync.returncode != 0:
        findings.append({"skill": "*", "finding": ".agents/skills mirror out of date: " + sync.stdout.strip().splitlines()[-1]})
    return {"skills": len(skills), "engine_tools": len(tools), "tools_referenced": len(used_tools),
            "findings": findings, "pass": not findings}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()
    r = lint()
    if a.json:
        print(json.dumps(r, ensure_ascii=False, indent=1))
    else:
        for f in r["findings"]:
            print(f"{f['skill']}: {f['finding']}")
        print(f"skills_lint: {r['skills']} skills, {r['tools_referenced']} tools referenced / {r['engine_tools']} registered, "
              f"{len(r['findings'])} findings")
    return 0 if r["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
