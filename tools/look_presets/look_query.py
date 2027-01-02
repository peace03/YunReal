#!/usr/bin/env python3
"""YunReal 경량 룩 프리셋 사전 조회 및 엔진 스키마 검증 도구 (표준 라이브러리 전용, 읽기 전용).

인덱스·검색 패턴 참고: petergpt/cpp-3d-styles (MIT, styles.py)의 토큰 정규화, 별칭 확장,
1-편집거리 오타 보정, IDF+구문 가중치, 패싯 필터, 유사 프리셋 추천 패턴을 YunReal
LookPresetPack(JSON)에 맞게 경량 재구현했습니다. 네트워크·외부 프로세스·파일 삭제를 수행하지 않습니다.
"""
from __future__ import annotations

import argparse
import json
import math
import re
import sys
import unicodedata
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent
DEFAULT_CATALOG = HERE / "look_catalog.json"
DEFAULT_PACK = HERE / "cinematic_looks.pack.json"

FACET_FIELDS = ("category", "mood", "light", "colour", "camera_tone", "source", "verified")
STOPWORDS = {
    "a", "an", "and", "as", "at", "by", "for", "from", "in", "is", "it", "look", "looks",
    "make", "me", "of", "on", "or", "preset", "scene", "show", "style", "the", "to", "with",
    "룩", "프리셋", "스타일", "장면", "씬", "보여줘", "찾아줘",
}

# 한영 동의어·별칭 확장 테이블 (질의 확장용)
ALIASES: dict[str, tuple[str, ...]] = {
    "night": ("야간", "밤", "dark", "moonlight", "neon"),
    "야간": ("night", "밤", "moonlight", "neon", "streetlamp"),
    "밤": ("night", "야간"),
    "rain": ("비", "wet", "droplets", "젖은도로"),
    "비": ("rain", "wet", "droplets"),
    "fog": ("안개", "haze", "mist", "해무"),
    "안개": ("fog", "haze", "mist", "해무"),
    "해무": ("sea", "fog", "haze", "mist"),
    "sunset": ("노을", "일몰", "golden", "amber"),
    "노을": ("sunset", "golden", "amber", "골든아워"),
    "골든아워": ("golden", "sunset", "warm"),
    "storm": ("폭풍", "thunderhead", "overcast", "clouds"),
    "폭풍": ("storm", "thunderhead", "overcast"),
    "흑백": ("monochrome", "noir", "black", "white"),
    "monochrome": ("흑백", "noir", "bw"),
    "bw": ("monochrome", "흑백", "noir"),
    "noir": ("누아르", "monochrome", "chiaroscuro"),
    "누아르": ("noir", "chiaroscuro", "monochrome"),
    "neon": ("네온", "cyberpunk", "night"),
    "네온": ("neon", "cyberpunk", "night"),
    "studio": ("스튜디오", "pbr", "rim", "macro"),
    "스튜디오": ("studio", "pbr", "rim", "macro"),
    "underwater": ("수중", "teal", "ocean"),
    "수중": ("underwater", "teal", "ocean"),
    "macro": ("매크로", "접사", "closeup", "dof"),
    "매크로": ("macro", "closeup", "dof"),
    "달빛": ("moonlight", "silhouette", "backlit"),
    "역광": ("backlit", "silhouette", "glacial"),
    "실내": ("interior", "practical", "window", "nordic"),
    "숲": ("forest", "dappled", "foliage"),
    "설원": ("snow", "glacial", "alpine"),
    "구름": ("clouds", "cumulus", "overcast"),
    "심도": ("dof", "shallow", "bokeh", "macro"),
    "빛줄기": ("god", "rays", "crepuscular", "haze"),
}

NAME_RE = re.compile(r"^[a-z0-9_]{1,48}$")
MAX_PACK_BYTES = 256 * 1024
MAX_PACK_PRESETS = 64


def simple(text: str) -> str:
    """소문자화·악센트 제거·영숫자/한글 음절만 남기는 정규화."""
    norm = unicodedata.normalize("NFKC", text.lower())
    norm = "".join(c for c in norm if unicodedata.category(c) != "Mn")
    norm = re.sub(r"['’_-]+", " ", norm)
    return re.sub(r"[^a-z0-9가-힣]+", " ", norm).strip()


def tokens(text: str) -> list[str]:
    out: list[str] = []
    for w in simple(text).split():
        if w in STOPWORDS:
            continue
        if len(w) >= 2 or ("\uac00" <= w <= "\ud7a3"):
            out.append(w)
    return out


def one_edit(a: str, b: str) -> bool:
    """1-편집거리(삽입·삭제·치환·인접 전치) 여부."""
    if len(a) > len(b):
        a, b = b, a
    if len(b) - len(a) > 1:
        return False
    i = 0
    while i < len(a) and a[i] == b[i]:
        i += 1
    if len(a) < len(b):
        return a[i:] == b[i + 1 :]
    if i == len(a):
        return False
    return a[i + 1 :] == b[i + 1 :] or (
        i + 1 < len(a)
        and a[i] == b[i + 1]
        and a[i + 1] == b[i]
        and a[i + 2 :] == b[i + 2 :]
    )


def load_data(
    catalog_path: Path = DEFAULT_CATALOG,
    pack_path: Path | None = None,
) -> tuple[dict[str, Any], dict[str, dict[str, Any]]]:
    catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
    resolved_pack = pack_path or (catalog_path.parent / catalog.get("pack_file", DEFAULT_PACK.name))
    pack_map: dict[str, dict[str, Any]] = {}
    if resolved_pack.is_file():
        pack_doc = json.loads(resolved_pack.read_text(encoding="utf-8"))
        for entry in pack_doc.get("presets", []):
            pack_map[entry["name"]] = entry
    return catalog, pack_map


def _doc_terms(entry: dict[str, Any]) -> dict[str, float]:
    """프리셋 항목별 가중 토큰 맵 생성."""
    weights: dict[str, float] = {}

    def add(text: str, weight: float) -> None:
        for tok in tokens(text):
            weights[tok] = max(weights.get(tok, 0.0), weight)

    add(entry["name"].replace("_", " "), 12.0)
    add(entry.get("title_ko", ""), 11.0)
    for alias in entry.get("aliases", []):
        add(alias, 10.0)
    for tag in entry.get("tags", []):
        add(tag, 8.0)
    for f in ("category", "mood", "light", "colour", "camera_tone"):
        add(str(entry.get(f, "")), 6.0)
    add(entry.get("summary_ko", ""), 3.5)
    return weights


def _expand_term(word: str, vocab: set[str]) -> dict[str, float]:
    variants: dict[str, float] = {word: 1.0}
    if word.isascii() and len(word) > 3:
        if word.endswith("s"):
            variants[word[:-1]] = 0.9
        else:
            variants[word + "s"] = 0.9
    if len(word) >= 3:
        for v in vocab:
            if v.startswith(word) and v != word:
                variants.setdefault(v, 0.72)
            elif word.isascii() and v.isascii() and len(word) >= 4 and one_edit(word, v):
                variants.setdefault(v, 0.65)
    for alt in ALIASES.get(word, ()):
        variants.setdefault(simple(alt), 0.78)
    return variants


def search_presets(
    catalog: dict[str, Any],
    query: str = "",
    *,
    filters: dict[str, str | None] | None = None,
    limit: int = 8,
) -> list[dict[str, Any]]:
    entries: list[dict[str, Any]] = list(catalog.get("presets", []))
    filters = filters or {}

    for field in FACET_FIELDS:
        val = filters.get(field)
        if val:
            target = val.strip().lower()
            entries = [e for e in entries if str(e.get(field, "")).lower() == target]

    q_norm = simple(query)
    if not q_norm:
        return entries[:limit]

    # 정확한 이름 매치 우선
    q_slug = q_norm.replace(" ", "_")
    for e in entries:
        if e["name"] == q_slug or simple(e.get("title_ko", "")) == q_norm:
            return [e]

    doc_maps = {e["name"]: _doc_terms(e) for e in entries}
    df: dict[str, int] = {}
    for wmap in doc_maps.values():
        for tok in wmap:
            df[tok] = df.get(tok, 0) + 1
    vocab = set(df)
    n_docs = max(1, len(entries))
    q_terms = list(dict.fromkeys(tokens(query)))[:24]

    scored: list[tuple[float, dict[str, Any]]] = []
    for e in entries:
        wmap = doc_maps[e["name"]]
        hits: list[float] = []
        for term in q_terms:
            best = 0.0
            for var, factor in _expand_term(term, vocab).items():
                if var in wmap:
                    idf = min(3.0, 1.0 + 0.5 * math.log((n_docs + 2.0) / (df[var] + 2.0)))
                    best = max(best, wmap[var] * idf * factor)
            if best > 0.0:
                hits.append(best)
        score = 0.0
        if hits:
            hits.sort(reverse=True)
            score = sum(v * (1.0 if i < 3 else 0.55 ** (i - 2)) for i, v in enumerate(hits)) * (
                1.0 + 0.4 * min(3, len(hits))
            )
        # 구문 보너스
        name_text = simple(e["name"].replace("_", " "))
        title_text = simple(e.get("title_ko", ""))
        if q_norm in name_text or q_norm in title_text:
            score += 35.0
        for alias in e.get("aliases", []):
            if q_norm in simple(alias):
                score += 25.0
        if score > 0.0:
            scored.append((score, e))

    scored.sort(key=lambda pair: (-pair[0], pair[1]["name"]))
    if not scored:
        return []
    cutoff = 0.3 * scored[0][0]
    return [e for s, e in scored if s >= cutoff][:limit]


def find_related(catalog: dict[str, Any], name: str, limit: int = 5) -> list[dict[str, Any]]:
    entries = catalog.get("presets", [])
    target = next((e for e in entries if e["name"] == name), None)
    if target is None:
        raise KeyError(f"알 수 없는 프리셋 이름입니다: {name}")

    t_tags = {simple(t) for t in target.get("tags", [])}
    facet_weights = {
        "category": 8.0,
        "light": 6.0,
        "mood": 4.0,
        "colour": 4.0,
        "camera_tone": 3.0,
    }
    ranked: list[tuple[float, dict[str, Any]]] = []
    for e in entries:
        if e["name"] == name:
            continue
        pts = sum(w for k, w in facet_weights.items() if e.get(k) == target.get(k))
        e_tags = {simple(t) for t in e.get("tags", [])}
        pts += 2.5 * len(t_tags & e_tags)
        ranked.append((pts, e))
    ranked.sort(key=lambda pair: (-pair[0], pair[1]["name"]))
    return [e for _, e in ranked[:limit]]


def list_facets(catalog: dict[str, Any]) -> dict[str, list[str]]:
    entries = catalog.get("presets", [])
    return {
        field: sorted({str(e[field]) for e in entries if field in e and e[field]})
        for field in FACET_FIELDS
    }


def _extract_cpp_struct_fields(header_text: str, struct_name: str) -> set[str]:
    """C++ 애그리게이트 구조체 본문에서 멤버 변수명을 정적 추출한다."""
    m = re.search(rf"\bstruct\s+{re.escape(struct_name)}\s*\{{", header_text)
    if not m:
        raise ValueError(f"헤더에서 struct {struct_name} 을 찾지 못했습니다.")
    start = m.end()
    depth = 1
    pos = start
    while pos < len(header_text) and depth > 0:
        ch = header_text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
        pos += 1
    body = header_text[start : pos - 1]
    fields: set[str] = set()
    for raw_line in body.splitlines():
        line = raw_line.split("//", 1)[0].strip()
        if not line or line.startswith("#") or line.startswith("/*") or line.startswith("*"):
            continue
        if "(" in line and "=" not in line:
            continue
        # 예: `f32 exposure_ev = 0.0f;` 또는 `std::array<f32, 3> color{1.0f, 0.96f, 0.9f};`
        decl = re.split(r"[={;]", line, maxsplit=1)[0].strip()
        ident = re.search(r"([a-zA-Z_][a-zA-Z0-9_]*)$", decl)
        if ident:
            fields.add(ident.group(1))
    return fields


def _extract_builtin_names(builtin_header: str) -> set[str]:
    m = re.search(r'R"JSON\((.*)\)JSON"', builtin_header, flags=re.S)
    if not m:
        raise ValueError("look_builtin.hpp에서 kBuiltinLookPresetsJson을 찾지 못했습니다.")
    doc = json.loads(m.group(1))
    return {p["name"] for p in doc.get("presets", [])}


def validate_against_engine(
    repo_root: Path,
    catalog_path: Path = DEFAULT_CATALOG,
    pack_path: Path = DEFAULT_PACK,
) -> list[str]:
    """팩 JSON·카탈로그와 엔진 C++ 스키마(components.hpp, look_preset.hpp, look_builtin.hpp) 대조."""
    errors: list[str] = []
    if not pack_path.is_file():
        return [f"팩 파일 없음: {pack_path}"]
    pack_bytes = pack_path.read_bytes()
    if len(pack_bytes) > MAX_PACK_BYTES:
        errors.append(f"팩 크기 초과: {len(pack_bytes)} > {MAX_PACK_BYTES}")

    pack_doc = json.loads(pack_bytes.decode("utf-8"))
    catalog_doc = json.loads(catalog_path.read_text(encoding="utf-8"))

    if list(pack_doc.keys()) != ["presets"]:
        errors.append(f"팩 최상위 키는 ['presets']만 허용됩니다: {list(pack_doc.keys())}")
    presets = pack_doc.get("presets", [])
    if not isinstance(presets, list) or not (1 <= len(presets) <= MAX_PACK_PRESETS):
        errors.append(f"팩 프리셋 개수 범위 위반(1..{MAX_PACK_PRESETS}): {len(presets)}")

    comp_hdr = (repo_root / "engine/ecs/include/yunreal/ecs/components.hpp").read_text(encoding="utf-8")
    look_hdr = (repo_root / "engine/scene/include/yunreal/scene/look_preset.hpp").read_text(encoding="utf-8")
    builtin_hdr = (repo_root / "engine/scene/src/look_builtin.hpp").read_text(encoding="utf-8")

    delta_fields = _extract_cpp_struct_fields(look_hdr, "LookDelta")
    preset_fields = _extract_cpp_struct_fields(look_hdr, "LookPreset")
    comp_schemas = {
        "directional_light": _extract_cpp_struct_fields(comp_hdr, "DirectionalLight"),
        "sky_atmosphere": _extract_cpp_struct_fields(comp_hdr, "SkyAtmosphere"),
        "post_process_volume": _extract_cpp_struct_fields(comp_hdr, "PostProcessVolume"),
    }
    builtin_names = _extract_builtin_names(builtin_hdr)

    seen_pack: set[str] = set()
    for p in presets:
        extra_top = set(p.keys()) - preset_fields
        if extra_top:
            errors.append(f"{p.get('name', '?')}: LookPreset 미정의 키 {sorted(extra_top)}")
        name = p.get("name", "")
        if not NAME_RE.match(name):
            errors.append(f"잘못된 프리셋 이름 규칙: {name!r}")
        if name in seen_pack:
            errors.append(f"팩 내부 중복 이름: {name}")
        if name in builtin_names:
            errors.append(f"내장 프리셋과 이름 충돌: {name}")
        seen_pack.add(name)

        look = p.get("look", {})
        if not isinstance(look, dict) or not look:
            errors.append(f"{name}: look 객체가 비어 있음")
            continue
        extra_delta = set(look.keys()) - delta_fields
        if extra_delta:
            errors.append(f"{name}: LookDelta 미정의 키 {sorted(extra_delta)}")
        for angle_key in ("sun_elevation_deg", "sun_azimuth_deg"):
            if angle_key in look:
                v = look[angle_key]
                if not isinstance(v, (int, float)) or not math.isfinite(v) or abs(v) > 720.0:
                    errors.append(f"{name}: {angle_key} 범위 오류({v})")
        for comp_key, allowed_fields in comp_schemas.items():
            if comp_key in look:
                obj = look[comp_key]
                if not isinstance(obj, dict):
                    errors.append(f"{name}.{comp_key}: JSON 객체가 아님")
                    continue
                unknown = set(obj.keys()) - allowed_fields
                if unknown:
                    errors.append(f"{name}.{comp_key}: 엔진 미정의 필드 {sorted(unknown)}")

    # 카탈로그 일치성 검증
    cat_entries = catalog_doc.get("presets", [])
    cat_builtin = {e["name"] for e in cat_entries if e.get("source") == "builtin"}
    cat_pack = {e["name"] for e in cat_entries if e.get("source") == "pack"}
    if cat_builtin != builtin_names:
        errors.append(f"카탈로그 builtin 불일치: diff={sorted(cat_builtin ^ builtin_names)}")
    if cat_pack != seen_pack:
        errors.append(f"카탈로그 pack 불일치: diff={sorted(cat_pack ^ seen_pack)}")
    for e in cat_entries:
        if e.get("source") == "pack" and e.get("verified") not in ("verified", "unverified"):
            errors.append(f"{e['name']}: 팩 프리셋은 verified가 'verified' 또는 'unverified'여야 함")
        for note in e.get("unsupported_features", []):
            if not str(note).startswith("미지원:"):
                errors.append(f"{e['name']}: 미지원 기능은 '미지원:' 접두어 필요 ({note})")

    return errors


def _format_show(entry: dict[str, Any], pack_entry: dict[str, Any] | None) -> str:
    status_map = {
        "builtin": "내장(엔진 기본)",
        "verified": "검증됨(렌더 확인)",
        "unverified": "미검증(렌더 확인 필요)",
    }
    status = status_map.get(entry["verified"], entry["verified"])
    lines = [
        f"{entry['name']} — {entry['title_ko']} [{status}]",
        f"분류: {entry['category']} | 분위기: {entry['mood']} | 조명: {entry['light']} | 색감: {entry['colour']} | 톤: {entry['camera_tone']}",
        f"요약: {entry['summary_ko']}",
        f"출처 참고: {entry.get('source_ref', '-')}",
    ]
    if entry.get("unsupported_features"):
        lines.append("제한/미지원:")
        for u in entry["unsupported_features"]:
            lines.append(f"  - {u}")
    if entry["source"] == "pack":
        lines.append(
            "MCP 적용: scene.apply_look_preset "
            + json.dumps(
                {
                    "look_preset": entry["name"],
                    "look_pack_path": "tools/look_presets/cinematic_looks.pack.json",
                },
                ensure_ascii=False,
            )
        )
    else:
        lines.append(
            "MCP 적용: scene.apply_look_preset "
            + json.dumps({"look_preset": entry["name"]}, ensure_ascii=False)
        )
    if pack_entry:
        lines.append("LookDelta:")
        lines.append(json.dumps(pack_entry["look"], ensure_ascii=False, indent=2))
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="YunReal 경량 룩 프리셋 조회·검증 도구")
    parser.add_argument("--catalog", type=Path, default=DEFAULT_CATALOG, help="카탈로그 JSON 경로")
    parser.add_argument("--pack", type=Path, default=None, help="룩 프리셋 팩 JSON 경로")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_find = sub.add_parser("find", help="키워드·패싯으로 룩 프리셋 검색")
    p_find.add_argument("query", nargs="*", help="검색어 (한국어·영어)")
    for f in FACET_FIELDS:
        p_find.add_argument(f"--{f.replace('_', '-')}", dest=f)
    p_find.add_argument("--limit", type=int, default=8)
    p_find.add_argument("--json", action="store_true")

    p_show = sub.add_parser("show", help="프리셋 상세 및 MCP 적용 명령 보기")
    p_show.add_argument("name", help="프리셋 이름 (예: golden_valley_haze)")
    p_show.add_argument("--json", action="store_true")

    p_rel = sub.add_parser("related", help="유사한 룩 프리셋 추천")
    p_rel.add_argument("name", help="기준 프리셋 이름")
    p_rel.add_argument("--limit", type=int, default=5)
    p_rel.add_argument("--json", action="store_true")

    p_fac = sub.add_parser("facets", help="사용 가능한 패싯 값 목록")
    p_fac.add_argument("--json", action="store_true")

    p_val = sub.add_parser("validate", help="엔진 C++ 스키마와 팩/카탈로그 정적 검증")
    p_val.add_argument("--root", type=Path, default=HERE.parents[1], help="YunReal 저장소 루트")
    p_val.add_argument("--json", action="store_true")

    args = parser.parse_args(argv)
    catalog, pack_map = load_data(args.catalog, args.pack)

    if args.cmd == "find":
        filters = {f: getattr(args, f, None) for f in FACET_FIELDS}
        hits = search_presets(catalog, " ".join(args.query), filters=filters, limit=args.limit)
        if args.json:
            print(json.dumps(hits, ensure_ascii=False, indent=2))
        elif not hits:
            print("일치하는 룩 프리셋이 없습니다. `facets`로 필터 값을 확인하세요.")
        else:
            for e in hits:
                tag = {"builtin": "내장", "verified": "검증", "unverified": "미검증"}.get(e["verified"], e["verified"])
                print(
                    f"{e['name']:<26} [{tag}] {e['title_ko']} — "
                    f"{e['light']}/{e['mood']}/{e['colour']} | {e['summary_ko']}"
                )
        return 0

    if args.cmd == "show":
        entry = next((e for e in catalog["presets"] if e["name"] == args.name), None)
        if entry is None:
            print(f"오류: 알 수 없는 프리셋 '{args.name}'", file=sys.stderr)
            return 1
        pack_entry = pack_map.get(entry["name"])
        if args.json:
            out = dict(entry)
            if pack_entry:
                out["look"] = pack_entry["look"]
            print(json.dumps(out, ensure_ascii=False, indent=2))
        else:
            print(_format_show(entry, pack_entry))
        return 0

    if args.cmd == "related":
        try:
            rel = find_related(catalog, args.name, limit=args.limit)
        except KeyError as exc:
            print(f"오류: {exc}", file=sys.stderr)
            return 1
        if args.json:
            print(json.dumps(rel, ensure_ascii=False, indent=2))
        else:
            for e in rel:
                tag = {"builtin": "내장", "verified": "검증", "unverified": "미검증"}.get(e["verified"], e["verified"])
                print(f"{e['name']:<26} [{tag}] {e['title_ko']} — {e['summary_ko']}")
        return 0

    if args.cmd == "facets":
        fac = list_facets(catalog)
        if args.json:
            print(json.dumps(fac, ensure_ascii=False, indent=2))
        else:
            for k, vals in fac.items():
                print(f"{k}: {', '.join(vals)}")
        return 0

    if args.cmd == "validate":
        pack_file = args.pack or (args.catalog.parent / catalog.get("pack_file", DEFAULT_PACK.name))
        errs = validate_against_engine(args.root, args.catalog, pack_file)
        if args.json:
            print(json.dumps({"ok": not errs, "errors": errs}, ensure_ascii=False, indent=2))
        elif errs:
            for err in errs:
                print(f"ERROR: {err}")
        else:
            print(
                f"OK: catalog={len(catalog['presets'])}종 "
                f"(builtin={sum(1 for e in catalog['presets'] if e['source'] == 'builtin')}, "
                f"pack={len(pack_map)}종, 엔진 스키마 일치)"
            )
        return 1 if errs else 0

    return 1


if __name__ == "__main__":
    sys.exit(main())
