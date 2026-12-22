#!/usr/bin/env python3
"""Skill routing evaluation (item 215, Phase E5).

Two routers over docs/experiments/phase_e5/routing_eval.json (30 requests, Korean + English; --eval picks
another set, e.g. docs/experiments/phase_f2b/routing_eval.json with 38):
  keyword  deterministic: parses the yunreal-expert routing table (keywords column) and picks the row with
           the most keyword hits; Hangul keywords match as substrings, Latin keywords at a word start,
           case-insensitive; ties go to the upper row; no hit -> "none" (counts as wrong).
  llm      `claude -p` with only the skills' frontmatter (name + description, like Claude Code's own skill
           selection), one call for all items, answer parsed as JSON {id: skill}.

  python -P scripts/skill_route_eval.py [--router keyword|llm|both] [--model haiku] [--out results.json]
Exit code 0 when every router run reaches --min-accuracy (0.9), else 1.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SKILLS = os.path.join(REPO, ".claude", "skills")
EVAL = os.path.join(REPO, "docs", "experiments", "phase_e5", "routing_eval.json")
HANGUL = re.compile(r"[\uac00-\ud7a3]")


def routing_table():
    with open(os.path.join(SKILLS, "yunreal-expert", "SKILL.md"), encoding="utf-8") as f:
        text = f.read()
    rows = []
    for m in re.finditer(r"^\| `(yunreal-[a-z-]+)` \| [^|]* \| ([^|]+) \|$", text, re.M):
        rows.append((m.group(1), [k.strip().lower() for k in m.group(2).split(",") if k.strip()]))
    return rows


def keyword_hits(q, kw):
    q = q.lower()
    if HANGUL.search(kw):
        return q.count(kw)
    return len(re.findall(r"(?<![a-z0-9_])" + re.escape(kw), q))


def route_keyword(q, rows):
    best, best_n = "none", 0
    for name, kws in rows:
        n = sum(keyword_hits(q, k) for k in kws)
        if n > best_n:
            best, best_n = name, n
    return best


def skill_descriptions():
    out = []
    for name in sorted(os.listdir(SKILLS)):
        p = os.path.join(SKILLS, name, "SKILL.md")
        if not name.startswith("yunreal-") or name == "yunreal-expert" or not os.path.isfile(p):
            continue
        with open(p, encoding="utf-8") as f:
            text = f.read()
        m = re.search(r"^description:\s*(.+)$", text, re.M)
        out.append((name, m.group(1).strip() if m else ""))
    return out


def route_llm(items, model):
    skills = "\n".join(f"- {n}: {d}" for n, d in skill_descriptions())
    reqs = "\n".join(f"{it['id']}. {it['q']}" for it in items)
    prompt = ("You route game-engine requests to exactly one skill. Skills (name: description):\n" + skills +
              "\n\nFor each request pick the single best skill by its main deliverable. Reply with JSON only, "
              "an object mapping the request number (string) to the skill name, no prose.\n\nRequests:\n" + reqs)
    t0 = time.time()
    r = subprocess.run(["claude", "-p", "--model", model, "--output-format", "text"], input=prompt,
                       capture_output=True, text=True, encoding="utf-8", timeout=600, shell=(os.name == "nt"))
    m = re.search(r"\{.*\}", r.stdout, re.S)
    if r.returncode != 0 or not m:
        raise RuntimeError(f"claude -p failed ({r.returncode}): {r.stdout[:300]} {r.stderr[:300]}")
    ans = json.loads(m.group(0))
    return {int(k): v.strip() for k, v in ans.items()}, round(time.time() - t0, 1)


def score(items, picks):
    rows, ok = [], 0
    for it in items:
        got = picks.get(it["id"], "none")
        hit = got == it["expect"]
        ok += hit
        rows.append({"id": it["id"], "lang": it["lang"], "expect": it["expect"], "got": got, "ok": hit})
    by_lang = {}
    for r in rows:
        a = by_lang.setdefault(r["lang"], [0, 0])
        a[0] += r["ok"]
        a[1] += 1
    return {"accuracy": round(ok / len(items), 4), "correct": ok, "total": len(items),
            "by_lang": {k: f"{v[0]}/{v[1]}" for k, v in by_lang.items()},
            "misses": [r for r in rows if not r["ok"]]}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router", choices=["keyword", "llm", "both"], default="keyword")
    ap.add_argument("--model", action="append", help="claude -p model alias (repeatable), default haiku")
    ap.add_argument("--min-accuracy", type=float, default=0.9)
    ap.add_argument("--out")
    ap.add_argument("--eval", default=EVAL, help="question set (default: the E5 30 items)")
    a = ap.parse_args()
    with open(a.eval, encoding="utf-8") as f:
        items = json.load(f)["items"]
    res = {}
    if a.router in ("keyword", "both"):
        rows = routing_table()
        res["keyword"] = score(items, {it["id"]: route_keyword(it["q"], rows) for it in items})
    if a.router in ("llm", "both"):
        for model in a.model or ["haiku"]:
            picks, secs = route_llm(items, model)
            res[f"llm:{model}"] = dict(score(items, picks), seconds=secs)
    for k, v in res.items():
        print(f"{k}: {v['correct']}/{v['total']} = {v['accuracy']:.1%} by_lang={v['by_lang']} "
              f"misses={[(m['id'], m['got']) for m in v['misses']]}")
    if a.out:
        os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
        with open(a.out, "w", encoding="utf-8") as f:
            json.dump(res, f, indent=1, ensure_ascii=False)
    return 0 if all(v["accuracy"] >= a.min_accuracy for v in res.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
