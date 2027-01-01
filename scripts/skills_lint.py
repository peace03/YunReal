#!/usr/bin/env python3
"""Lint all YunReal agent skills (Phase E5 + Skill Architecture Phase 1).

Checks every .claude/skills/<name>/SKILL.md (including shared skills):
  - Standard YAML frontmatter:
      name (== folder name, kebab-case, <= 64 chars)
      stage (non-empty list; values in plan|art|dev|qa)
      triggers (non-empty list of strings)
      summary (non-empty single line, <= 160 chars)
      references (list of relative paths; each must exist inside the skill folder)
      description (1..1024 chars)
  - Total line count of SKILL.md: warning if > 80 lines, error if empty or >= 400 lines
  - Required sections "## 언제" and "## 연계" (except yunreal-expert)
  - Every MCP tool referenced in backticks (`domain.tool`) in SKILL.md and references/*.md is
    registered by the engine, excluding only explicitly catalogued non-tool field/API tokens
  - Every repo path in backticks (scripts/..., docs/..., samples/..., packs/..., tools/...) exists
  - Every non-expert skill is listed in yunreal-expert's router table, and no missing skills are listed
  - skills_sync.py --check passes (INDEX.json, router table, .agents/skills mirror)

  python -P scripts/skills_lint.py [--json] [--self-test]
Exit code 0 clean, 1 findings.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import skills_sync  # noqa: E402

REPO = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))
SKILLS = os.path.join(REPO, ".claude", "skills")
VALID_STAGES = set(skills_sync.STAGES)
MAX_SKILL_LINES_WARN = 80

TOOL_DEF = re.compile(r'(?:\.name\s*=\s*|register_hook_tool\(\s*|register_tool\(\s*)"([a-z_]+\.[a-z_]+)"')
TOOL_REF = re.compile(r"`([a-z_]+\.[a-z_]+)(?=[`\s{(])")
PATH_REF = re.compile(r"`((?:scripts|docs|samples|engine|apps|tests|packs|tools)/[^`\s*<>]+?)`")

# Explicitly catalogued dotted identifiers that are JSON/recipe/report fields, budget keys, or script/math APIs.
# Keeping this an explicit allowlist ensures real unknown MCP tools (both unknown domains and unknown tools on
# known domains) are still caught.
NON_TOOL_TOKENS = {
    # Perf budget keys
    "first_use.pipelines",
    # Character / hair / face / skin recipe & report JSON fields (Phase J-1..J-4b)
    "curl.shape",
    "lids.crease_mm",
    "mesh.fairing",
    "portrait.crease_mm",
    "portrait.teeth",
    "report.retargeted",
    "style.bangs_wisps",
    # Shader FX recipe / parameter JSON fields (Phase I-4)
    "dissolve.progress",
    "fluid.intensity",
    # Script runtime APIs & math vector components
    "ctx.save",
    "yr.call",
    "a.x",
    "a.z",
    "c.x",
    "c.z",
}

FILE_EXT = (
    ".py", ".json", ".md", ".ps1", ".cpp", ".hpp", ".txt", ".png", ".wav", ".slang",
    ".cmake", ".glb", ".gltf", ".fbx", ".ts", ".luau", ".srt", ".jpg", ".html",
    ".efkefc", ".blend", ".zip",
)


def engine_tools(repo: str = REPO) -> set[str]:
    names: set[str] = set()
    for top in ("engine", "apps"):
        top_dir = os.path.join(repo, top)
        if not os.path.isdir(top_dir):
            continue
        for d, _, files in os.walk(top_dir):
            for f in files:
                if f.endswith((".cpp", ".hpp", ".inl")):
                    with open(os.path.join(d, f), encoding="utf-8", errors="replace") as fh:
                        names.update(TOOL_DEF.findall(fh.read()))
    return names


def check_tool_refs(text: str, registered_tools: set[str]) -> tuple[set[str], list[str]]:
    """Return (referenced_tools, unknown_tools) for backticked `domain.tool` tokens in text."""
    used: set[str] = set()
    unknown: list[str] = []
    for t in sorted(set(TOOL_REF.findall(text)) - NON_TOOL_TOKENS):
        if t.endswith(FILE_EXT) or ("." + t.split(".")[1]) in FILE_EXT:
            continue
        used.add(t)
        if t not in registered_tools:
            unknown.append(t)
    return used, unknown


def lint_skill_text(
    name: str,
    text: str,
    registered_tools: set[str],
    skill_dir: str | None = None,
    repo: str = REPO,
    extra_ref_texts: dict[str, str] | None = None,
) -> tuple[list[dict], list[dict], set[str]]:
    """Lint one skill's SKILL.md (and optional references) and return (findings, warnings, used_tools)."""
    findings: list[dict] = []
    warnings: list[dict] = []
    used_tools: set[str] = set()

    def bad(msg: str) -> None:
        findings.append({"skill": name, "finding": msg})

    def warn(msg: str) -> None:
        warnings.append({"skill": name, "warning": msg})

    total_lines = len(text.replace("\r\n", "\n").splitlines())
    if total_lines > MAX_SKILL_LINES_WARN:
        warn(f"SKILL.md has {total_lines} lines (> {MAX_SKILL_LINES_WARN})")

    meta, body = skills_sync.parse_frontmatter(text)
    if meta is None:
        bad("missing YAML frontmatter")
        return findings, warnings, used_tools

    if meta.get("name") != name:
        bad(f"frontmatter name {meta.get('name')!r} != folder {name!r}")
    if not re.fullmatch(r"[a-z0-9]+(-[a-z0-9]+)*", name) or len(name) > 64:
        bad("name must be kebab-case <= 64 chars")

    stage = meta.get("stage")
    if not isinstance(stage, list) or not stage:
        bad("frontmatter missing non-empty list `stage`")
    else:
        invalid_stages = [s for s in stage if s not in VALID_STAGES]
        if invalid_stages:
            bad(f"invalid stage values {invalid_stages} (allowed: {sorted(VALID_STAGES)})")

    triggers = meta.get("triggers")
    if not isinstance(triggers, list) or not triggers:
        bad("frontmatter missing non-empty list `triggers`")

    summary = meta.get("summary")
    if not isinstance(summary, str) or not summary.strip() or "\n" in summary or len(summary) > 160:
        bad("frontmatter `summary` must be a non-empty single line (<= 160 chars)")

    references = meta.get("references")
    if not isinstance(references, list):
        bad("frontmatter missing list `references` (use `[]` if none)")
    elif skill_dir is not None:
        for ref in references:
            ref_path = os.path.join(skill_dir, ref)
            if not os.path.isfile(ref_path):
                bad(f"missing frontmatter reference `{ref}`")

    desc = meta.get("description", "")
    if not isinstance(desc, str) or not desc or len(desc) > 1024:
        bad(f"description length {len(desc) if isinstance(desc, str) else 0} (need 1..1024)")

    body_lines = body.strip().splitlines()
    if not body_lines or len(body_lines) >= 400:
        bad(f"body has {len(body_lines)} lines")
    if name != "yunreal-expert":
        if "## 언제" not in body:
            bad("missing '## 언제' section")
        if "## 연계" not in body:
            bad("missing '## 연계' section")

    docs_to_scan = [("SKILL.md", body)]
    if extra_ref_texts:
        docs_to_scan.extend(extra_ref_texts.items())
    elif skill_dir is not None and isinstance(references, list):
        for ref in references:
            ref_path = os.path.join(skill_dir, ref)
            if ref.endswith(".md") and os.path.isfile(ref_path):
                with open(ref_path, encoding="utf-8") as fh:
                    docs_to_scan.append((ref, fh.read()))

    for doc_label, doc_text in docs_to_scan:
        used, unknown = check_tool_refs(doc_text, registered_tools)
        used_tools.update(used)
        for t in unknown:
            suffix = "" if doc_label == "SKILL.md" else f" (in {doc_label})"
            bad(f"unknown MCP tool `{t}`{suffix}")
        for path in sorted(set(PATH_REF.findall(doc_text))):
            clean = path.rstrip(".,)").split("#")[0]
            if "<" in clean or "{" in clean:
                continue
            if not os.path.exists(os.path.join(repo, clean)):
                suffix = "" if doc_label == "SKILL.md" else f" (in {doc_label})"
                bad(f"missing path `{clean}`{suffix}")

    return findings, warnings, used_tools


def lint() -> dict:
    tools = engine_tools(REPO)
    findings: list[dict] = []
    warnings: list[dict] = []
    skills: dict[str, str] = {}
    for name in sorted(os.listdir(SKILLS)):
        skill_dir = os.path.join(SKILLS, name)
        p = os.path.join(skill_dir, "SKILL.md")
        if os.path.isdir(skill_dir) and os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                skills[name] = f.read()

    used_tools: set[str] = set()
    for name, text in skills.items():
        f_list, w_list, u_set = lint_skill_text(
            name, text, tools, skill_dir=os.path.join(SKILLS, name), repo=REPO
        )
        findings.extend(f_list)
        warnings.extend(w_list)
        used_tools.update(u_set)

    router = skills.get("yunreal-expert", "")
    listed = set(re.findall(r"^\| `([a-z0-9-]+)` \|", router, re.M))
    for s in sorted(listed - set(skills)):
        findings.append({"skill": "yunreal-expert", "finding": f"router lists missing skill {s}"})
    for s in sorted(set(skills) - listed - {"yunreal-expert"}):
        findings.append({"skill": "yunreal-expert", "finding": f"router does not list {s}"})

    sync = subprocess.run(
        [sys.executable, "-P", os.path.join(REPO, "scripts", "skills_sync.py"), "--check"],
        capture_output=True,
        text=True,
    )
    if sync.returncode != 0:
        last = sync.stdout.strip().splitlines()[-1] if sync.stdout.strip() else sync.stderr.strip()
        findings.append({"skill": "*", "finding": "skills_sync --check failed: " + last})

    return {
        "skills": len(skills),
        "engine_tools": len(tools),
        "tools_referenced": len(used_tools),
        "findings": findings,
        "warnings": warnings,
        "pass": not findings,
    }


def self_test() -> int:
    """Verify false-positive fixes, strict unknown-tool detection, frontmatter checks, and 80-line warning."""
    reg = {"scene.patch", "render.capture_aov", "mesh.lint", "mesh.optimize"}

    # 1. Previously false-positive 9 parameter/report fields must pass
    fp_text = (
        "`curl.shape` `lids.crease_mm` `mesh.fairing` `portrait.crease_mm` `portrait.teeth` "
        "`report.retargeted` `style.bangs_wisps` `dissolve.progress` `fluid.intensity` "
        "`first_use.pipelines` `scene.patch` `render.capture_aov`"
    )
    used, unknown = check_tool_refs(fp_text, reg)
    assert unknown == [], f"expected no unknown tools for catalogued fields, got {unknown}"
    assert used == {"scene.patch", "render.capture_aov"}, f"unexpected used tools: {used}"

    # 2. Truly nonexistent tools MUST be caught (both known domain and unknown domain)
    bad_text = "Call `scene.nonexistent_tool`, `mesh.fake_op`, and `totally_fake.action`."
    _, unknown_bad = check_tool_refs(bad_text, reg)
    assert unknown_bad == ["mesh.fake_op", "scene.nonexistent_tool", "totally_fake.action"], (
        f"lint missed nonexistent tools: {unknown_bad}"
    )

    # 3. Over-80-lines triggers warning
    long_skill = (
        "---\nname: sample-skill\nstage: [dev]\ntriggers: [sample]\nsummary: one line\n"
        "references: []\ndescription: sample skill\n---\n\n## 언제\n\n## 연계\n" + ("\nline" * 75)
    )
    f_long, w_long, _ = lint_skill_text("sample-skill", long_skill, reg)
    assert not f_long, f"unexpected findings: {f_long}"
    assert any("> 80" in w["warning"] for w in w_long), f"expected >80 line warning, got {w_long}"

    # 4. Missing standard frontmatter fields must be caught
    incomplete = "---\nname: sample-skill\ndescription: old style\n---\n\n## 언제\n\n## 연계\n"
    f_inc, _, _ = lint_skill_text("sample-skill", incomplete, reg)
    msgs = [x["finding"] for x in f_inc]
    assert any("stage" in m for m in msgs), msgs
    assert any("triggers" in m for m in msgs), msgs
    assert any("summary" in m for m in msgs), msgs
    assert any("references" in m for m in msgs), msgs

    print("skills_lint --self-test: PASS (4/4 assertions)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    r = lint()
    if a.json:
        print(json.dumps(r, ensure_ascii=False, indent=1))
    else:
        for f in r["findings"]:
            print(f"[ERROR] {f['skill']}: {f['finding']}")
        for w in r["warnings"]:
            print(f"[WARN]  {w['skill']}: {w['warning']}")
        print(
            f"skills_lint: {r['skills']} skills, {r['tools_referenced']} tools referenced / "
            f"{r['engine_tools']} registered, {len(r['findings'])} findings, {len(r['warnings'])} warnings"
        )
    return 0 if r["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
