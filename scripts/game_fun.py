#!/usr/bin/env python3
"""Fun-mechanics selection for a game brief (skill .claude/skills/game-fun-mechanics).

  python -P scripts/game_fun.py --brief game-brief.md [--out <folder>] [--force]
  python -P scripts/game_fun.py --self-test

Picks 3-5 mechanics for the brief's genre (mechanics.json), fills "## Fun mechanics" and
"## Forbidden checklist" in the brief and writes <out>/fun_tuning.json (default: the brief's folder; design/tuning/ for design/brief.md).
Build hints `- genre:` and `- mechanics:` override the guess. Filled sections and an existing
fun_tuning.json are kept (they may hold hand tuning) unless --force. brief_to_slice.py calls this.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SKILL = os.path.join(HERE, "..", ".claude", "skills", "game-fun-mechanics")
SECTIONS = ("Fun mechanics", "Forbidden checklist")
COMBAT_FEEL_GENRES = ("action",)


def combat_feel_preset(genre):
    """Default combat feel tuning values (yunreal-combat-feel, 60 Hz fixed step)."""
    return {
        "schema_version": 1,
        "genre": genre,
        "fixed_dt_hz": 60,
        "hit_stop": {"min_ms": 30, "default_ms": 60, "max_ms": 90, "scale_with_damage": True, "local_actors_only": True, "forbid_during_dodge": True},
        "screen_shake": {"directional": True, "decay_ms": 150, "respect_camera_comfort": True, "continuous_forbidden": True},
        "knockback": {"weight_scaled": True, "mass_scale": {"light": 1.0, "medium": 0.45, "heavy": 0.15}, "arc_height_m": 0.35, "wall_impact_sound_and_dust": True},
        "flash_on_hit": {"enemy_white_min_ms": 30, "enemy_white_ms": 40, "enemy_white_max_ms": 50, "player_red_vignette_ms": 180, "require_sound": True},
        "damage_numbers": {"style": "pop-scale-fade", "duration_ms": 650, "crit_color": "gold", "crit_scale": 1.35, "crit_jitter": True, "max_active": 12, "pooled": True},
        "anticipation": {"min_ms": 80, "default_ms": 100, "max_ms": 120, "strike_speed_mult": 2.0},
        "follow_through": {"overshoot_ratio": 0.15, "easing": "ease-out", "secondary_delay_ms": [60, 100]},
        "sound_layers": {"layers": ["whoosh", "crack", "thump"], "pitch_jitter_pct": 5, "crit_bgm_duck_db": -2.0, "crit_bgm_duck_ms": 250},
        "particles": {"cone_deg": 35, "debris_gravity": 1.0, "sparks_gravity": 0.0, "color_by_material": True},
        "kill_confirm": {"last_enemy_or_boss_only": True, "slowmo_ms": 200, "slowmo_time_scale": 0.25, "bgm_duck_db": -4.0, "low_thud": True, "loot_physics_pop": True},
        "input_forgiveness": {"coyote_time_ms": 100, "input_buffer_ms": 120},
        "enemy_tells": {"heavy_tell_ms": 300, "visual_and_audio_required": True, "unique_per_attack": True, "mute_test_required": True},
    }

_spec = importlib.util.spec_from_file_location("slice_plan", os.path.join(HERE, "slice_plan.py"))
sp = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(sp)


def load():
    with open(os.path.join(SKILL, "mechanics.json"), encoding="utf-8") as f:
        return json.load(f)


def pick_genre(brief, data):
    """(genre, guessed). Explicit hint wins; else keyword count, the Genre line weighted 3x."""
    hint = brief["hints"].get("genre", "").lower()
    if hint:
        if hint not in data["genres"]:
            raise ValueError(f"unknown genre '{hint}' (use one of {', '.join(data['genres'])})")
        return hint, False
    genre_line = brief["fields"].get("genre", "").lower()
    rest = " ".join([brief["title"], brief["fields"].get("pitch", ""), brief["sections"].get("core loop", ""),
                     brief["sections"].get("in your words", "")]).lower()
    scores = {g: sum(3 * genre_line.count(w) + rest.count(w) for w in d["words"]) for g, d in data["genres"].items()}
    best = max(scores, key=scores.get)
    return (best if scores[best] else "narrative"), True


def select(brief, data=None):
    data = data or load()
    genre, guessed = pick_genre(brief, data)
    ids = [w for w in re.split(r"[\s,]+", brief["hints"].get("mechanics", "")) if w] or data["genres"][genre]["core"]
    bad = [i for i in ids if i not in data["mechanics"]]
    if bad or not 3 <= len(set(ids)) == len(ids) <= 5:
        raise ValueError(f"mechanics must be 3-5 different ids from mechanics.json, got: {', '.join(ids)}")
    zones = max(2, min(4, int(brief["hints"].get("zones", 3))))
    mechanics = []
    for n, i in enumerate(ids):
        m = data["mechanics"][i]
        mechanics.append({"id": i, "no": m["no"], "name": m["name"], "zone": n % zones + 1, "where": m["where"],
                          "engine": "implement in game script" if m["engine"] == "script" else "engine module not implemented (tier 3)",
                          "forbid": m["forbid"], "params": m["params"]})
    return {"schema_version": 1, "genre": genre, "genre_guessed": guessed, "fixed_dt_hz": 60, "mechanics": mechanics}


def section_bodies(cfg):
    mark = " *(guessed)*" if cfg["genre_guessed"] else ""
    lines = [f"장르: {cfg['genre']}{mark} · 초기 수치: `fun_tuning.json`"]
    for m in cfg["mechanics"]:
        note = " (엔진 모듈 미구현(3계층), 게임 스크립트에서 구현)" if "tier 3" in m["engine"] else ""
        lines.append(f"- {m['no']}. {m['name']} (`{m['id']}`) — 구역 {m['zone']}: {m['where']}{note}")
    gates = [f"- [ ] {m['name']}: {m['forbid']}" for m in cfg["mechanics"]]
    return "\n".join(lines), "\n".join(gates)


def fill_brief(text, cfg, force=False):
    for name, body in zip(SECTIONS, section_bodies(cfg)):
        m = re.search(rf"^##[ \t]+{name}[ \t]*$\n?(.*?)(?=^##[ \t]|\Z)", text, re.M | re.S)
        block = f"## {name}\n{body}\n"
        if not m:
            text = text.rstrip("\n") + "\n\n" + block
        elif force or not re.sub(r"<!--.*?-->", "", m.group(1), flags=re.S).strip():
            tail = text[m.end():]
            text = text[:m.start()] + block + ("\n" + tail if tail else "")
    return text


def apply(brief_path, out_dir=None, force=False):
    with open(brief_path, encoding="utf-8") as f:
        text = f.read()
    cfg = select(sp.parse_brief(text))
    if not out_dir:  # a project's design/brief.md keeps its numbers in design/tuning/
        out_dir = os.path.dirname(os.path.abspath(brief_path))
        if os.path.basename(out_dir) == "design":
            out_dir = os.path.join(out_dir, "tuning")
    os.makedirs(out_dir, exist_ok=True)
    tuning = os.path.join(out_dir, "fun_tuning.json")
    kept = None
    if os.path.exists(tuning) and not force:
        with open(tuning, encoding="utf-8") as f:
            kept = json.load(f)
    if kept:  # "{}" from `project new` is filled like a missing file
        cfg = kept
    else:
        with open(tuning, "w", encoding="utf-8", newline="\n") as f:
            json.dump(cfg, f, ensure_ascii=False, indent=1)
            f.write("\n")
    if cfg.get("genre") in COMBAT_FEEL_GENRES:
        cf_path = os.path.join(out_dir, "combat_feel.json")
        cf_kept = None
        if os.path.exists(cf_path) and not force:
            with open(cf_path, encoding="utf-8") as f:
                cf_kept = json.load(f)
        if not cf_kept:
            with open(cf_path, "w", encoding="utf-8", newline="\n") as f:
                json.dump(combat_feel_preset(cfg["genre"]), f, ensure_ascii=False, indent=1)
                f.write("\n")
    new = fill_brief(text, cfg, force)
    if new != text:
        with open(brief_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(new)
    return cfg


def self_test():
    data = load()
    assert sorted(m["no"] for m in data["mechanics"].values()) == list(range(1, 21))
    doc = ""  # genre table in SKILL.md, per-mechanic sections in the catalog
    for rel in ("SKILL.md", os.path.join("references", "mechanics-catalog.md")):
        with open(os.path.join(SKILL, rel), encoding="utf-8") as f:
            doc += f.read()
    for i, m in data["mechanics"].items():
        assert f"### {m['no']}. {m['name']} (`{i}`)" in doc, i
    for g, d in data["genres"].items():
        row = re.search(rf"^\| `{g}` [^|]*\| ([^|]+) \|", doc, re.M).group(1)
        assert [int(n) for n in re.findall(r"\d+", row)] == [data["mechanics"][i]["no"] for i in d["core"]], g
        assert 3 <= len(d["core"]) <= 5, g
    for genre_line, want in (("1인칭 탈출 퍼즐", "narrative"), ("액션 보스 전투", "action"),
                             ("roguelike survival", "roguelite"), ("타임어택 레이싱", "racing")):
        assert select(sp.parse_brief(f"# Game Brief: T\n**Genre:** {genre_line}\n"), data)["genre"] == want, want
    try:
        select(sp.parse_brief("## Build hints\n- mechanics: synergy\n"), data)
        raise AssertionError("one mechanic must be rejected")
    except ValueError:
        pass
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "game-brief.md")
        with open(p, "w", encoding="utf-8") as f:
            f.write("# Game Brief: T\n**Genre:** action\n\n## Fun mechanics\n<!-- auto -->\n\n## Build hints\n- zones: 2\n")
        before = sp.infer(sp.parse_brief(open(p, encoding="utf-8").read()))
        cfg = apply(p)
        text = open(p, encoding="utf-8").read()
        assert len(cfg["mechanics"]) == 5 and text.count("- [ ] ") == 5 and text.count("## Fun mechanics") == 1, text
        assert sp.infer(sp.parse_brief(text)) == before, "added sections must not change the slice plan"
        apply(p)
        assert open(p, encoding="utf-8").read() == text, "second run must change nothing"
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "design", "brief.md")
        os.makedirs(os.path.dirname(p))
        with open(p, "w", encoding="utf-8") as f:
            f.write("# Game Brief: T\n**Genre:** action\n")
        apply(p)
        assert os.path.isfile(os.path.join(d, "design", "tuning", "fun_tuning.json"))
        cf_path = os.path.join(d, "design", "tuning", "combat_feel.json")
        assert os.path.isfile(cf_path), "action brief must generate combat_feel.json"
        cf = json.load(open(cf_path, encoding="utf-8"))
        assert cf["hit_stop"]["default_ms"] == 60 and cf["input_forgiveness"]["coyote_time_ms"] == 100
        assert cf["input_forgiveness"]["input_buffer_ms"] == 120 and cf["enemy_tells"]["heavy_tell_ms"] == 300
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "design", "brief.md")
        os.makedirs(os.path.dirname(p))
        with open(p, "w", encoding="utf-8") as f:
            f.write("# Game Brief: T\n**Genre:** 1인칭 탈출 퍼즐\n")
        apply(p)
        assert os.path.isfile(os.path.join(d, "design", "tuning", "fun_tuning.json"))
        assert not os.path.exists(os.path.join(d, "design", "tuning", "combat_feel.json")), "narrative brief must not generate combat_feel.json"
    print("game_fun self-test OK")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--brief")
    ap.add_argument("--out", help="folder for fun_tuning.json (default: the brief's folder)")
    ap.add_argument("--force", action="store_true", help="regenerate the sections and fun_tuning.json")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if not a.brief:
        ap.error("--brief is required")
    try:
        cfg = apply(a.brief, a.out, a.force)
    except (OSError, ValueError) as e:
        print(e, file=sys.stderr)
        return 2
    print(json.dumps({"genre": cfg["genre"], "mechanics": [m["id"] for m in cfg["mechanics"]]}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
