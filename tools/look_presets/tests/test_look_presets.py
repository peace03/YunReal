"""YunReal 경량 룩 프리셋 팩·카탈로그·조회 도구 단위 테스트."""
from __future__ import annotations

import json
import re
import subprocess
import sys
import unittest
from pathlib import Path

TOOL_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TOOL_DIR.parents[1]
sys.path.insert(0, str(TOOL_DIR))

import look_query as lq  # noqa: E402


class TestLookPresetsSchema(unittest.TestCase):
    def test_validate_against_engine_headers(self) -> None:
        errors = lq.validate_against_engine(REPO_ROOT)
        self.assertEqual(errors, [], f"엔진 스키마 불일치 발견: {errors}")

    def test_pack_counts_and_size(self) -> None:
        pack_path = TOOL_DIR / "cinematic_looks.pack.json"
        raw = pack_path.read_bytes()
        self.assertLessEqual(len(raw), lq.MAX_PACK_BYTES)
        doc = json.loads(raw.decode("utf-8"))
        presets = doc["presets"]
        self.assertGreaterEqual(len(presets), 20)
        self.assertLessEqual(len(presets), 30)
        self.assertEqual(len(presets), 24)
        for p in presets:
            self.assertTrue(p["description"].startswith("[미검증]"), p["name"])

    def test_catalog_builtin_and_unverified_split(self) -> None:
        catalog, pack_map = lq.load_data()
        entries = catalog["presets"]
        builtins = [e for e in entries if e["source"] == "builtin"]
        packs = [e for e in entries if e["source"] == "pack"]
        self.assertEqual(len(builtins), 8)
        self.assertEqual(len(packs), 24)
        self.assertEqual(len(pack_map), 24)
        self.assertTrue(all(e["verified"] == "builtin" for e in builtins))
        self.assertTrue(all(e["verified"] == "unverified" for e in packs))


class TestLookQuerySearch(unittest.TestCase):
    def setUp(self) -> None:
        self.catalog, self.pack_map = lq.load_data()

    def test_korean_and_english_search(self) -> None:
        ko_hits = lq.search_presets(self.catalog, "야간 비 도로")
        self.assertTrue(ko_hits)
        self.assertEqual(ko_hits[0]["name"], "wet_street_night")

        en_hits = lq.search_presets(self.catalog, "bleach bypass silver")
        self.assertTrue(en_hits)
        self.assertEqual(en_hits[0]["name"], "bleach_bypass")

    def test_typo_tolerance(self) -> None:
        # 'monochrome'의 1-편집거리 오타 'monocrhome'
        hits = lq.search_presets(self.catalog, "monocrhome")
        names = [h["name"] for h in hits]
        self.assertIn("monochrome_pushed_35mm", names)

    def test_facet_filtering(self) -> None:
        hits = lq.search_presets(
            self.catalog,
            filters={"light": "night", "source": "pack"},
            limit=20,
        )
        self.assertGreaterEqual(len(hits), 4)
        self.assertTrue(all(h["light"] == "night" and h["source"] == "pack" for h in hits))

    def test_related_and_facets(self) -> None:
        rel = lq.find_related(self.catalog, "wet_street_night", limit=4)
        self.assertEqual(len(rel), 4)
        self.assertNotIn("wet_street_night", [r["name"] for r in rel])

        fac = lq.list_facets(self.catalog)
        self.assertIn("night_urban", fac["category"])
        self.assertIn("unverified", fac["verified"])
        self.assertIn("builtin", fac["verified"])

    def test_cli_subcommands(self) -> None:
        for argv in (
            ["find", "수중", "--json"],
            ["show", "wet_street_night", "--json"],
            ["related", "noir_chiaroscuro", "--json"],
            ["facets", "--json"],
            ["validate", "--root", str(REPO_ROOT), "--json"],
        ):
            proc = subprocess.run(
                [sys.executable, "-P", str(TOOL_DIR / "look_query.py"), *argv],
                capture_output=True,
                text=True,
                encoding="utf-8",
                check=False,
            )
            self.assertEqual(proc.returncode, 0, f"CLI 실패 {argv}: {proc.stderr}")
            data = json.loads(proc.stdout)
            if argv[0] == "validate":
                self.assertTrue(data["ok"])
            elif argv[0] == "show":
                self.assertEqual(data["name"], "wet_street_night")
                self.assertIn("look", data)


class TestSecurityNoUnsafeCalls(unittest.TestCase):
    def test_query_tool_is_readonly_and_offline(self) -> None:
        src = (TOOL_DIR / "look_query.py").read_text(encoding="utf-8")
        forbidden = (
            r"\bimport\s+(urllib|http|requests|socket|subprocess|shutil)\b",
            r"\bfrom\s+(urllib|http|requests|socket|subprocess|shutil)\b",
            r"\b(unlink|rmtree|remove|rmdir|system|popen)\s*\(",
        )
        for pat in forbidden:
            self.assertIsNone(re.search(pat, src), f"금지 패턴 감지: {pat}")


if __name__ == "__main__":
    unittest.main()
