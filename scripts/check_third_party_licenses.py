#!/usr/bin/env python3
"""Check that THIRD_PARTY_LICENSES.md has a notice for every shipped dependency (item 211).

Dependencies come from the CPMAddPackage blocks in cmake/Dependencies.cmake and SteamAudio.cmake (NAME + GITHUB_REPOSITORY or a github.com GIT_REPOSITORY)
plus a short list of non-CPM components (Slang from the Vulkan SDK, simdjson downloaded by fastgltf, the
vendored FastNoise Lite HLSL port). A notice is a level-2 heading whose text names the dependency's
"owner/repo" or repo name. Each notice must also carry a fenced license text or a license URL.
Headings that match no dependency must be on the allowlist (design references and asset notices),
so stale notices are caught too.

Usage:
  python scripts/check_third_party_licenses.py            # check the repository, exit 1 on problems
  python scripts/check_third_party_licenses.py --self-test
"""
from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

# Test-only dependencies never ship in a binary.
EXEMPT = {"catch2"}

# Components that are not CPM packages but still ship (or are compiled into the shaders).
EXTRA_REQUIRED = [
    ("slang", "shader-slang/slang"),
    ("simdjson", "simdjson/simdjson"),
    ("threadfit", "ycwdjb599-hub/ThreadFit"),  # Item 212: ported C++ core (engine/animation garment_threadfit*)
    ("misaki", "hexgrad/misaki"),  # Item 215: G2P rules ported to C++ (engine/audio_gen g2p*)
    ("directstorage", "microsoft/DirectStorage"),  # Phase G4-a: GDeflate HLSL shader ported to Slang (Apache-2.0)
    ("fidelityfx-fsr", "gpuopen-effects/fidelityfx-fsr"),  # Phase G4-c: ported to shaders/postfx/fsr1.slang
    ("groomlab", "thekesslereffect/groomlab"),  # Phase J-1: curl math adapted in engine/animation hair_curl*
    ("any-hair", "baitouwuya/any-hair"),  # Phase J-1: scalp flow and clearance adapted in hair_growth.cpp
    ("mhr", "facebookresearch/MHR"),  # Phase J-2: rig evaluation adapted in packs/body/tools/mhr_rig.py; model data is pack:body
    ("soft-porcelain", "azakhary/humanoit"),  # Phase J-3: three skin maps, modified, samples/skyline42/skin
    ("wobble-fx", "dxu/wobble-fx"),  # Interactive water: wave grid and bed light adapted in water_ripple.*
    ("reference-score", "paseriinu/reference-score"),  # Phase 1: vendored visual QA tool
    ("blender-skills", "el4cteo/blender-skills"),  # Offline Blender QA scripts in tools/blender_qa/
    ("nanolize", "nvlabs/nanolize"),  # Selective guard/selfcheck/feedback tools in tools/nanolize_guard/
    ("cpp-3d-styles", "petergpt/cpp-3d-styles"),  # Selective look preset catalog/query in tools/look_presets/
    ("mengto-skills", "mengto/skills"),  # Skill references and tools/design_audit/ (summarised, no upstream code)
]

# Notices with no matching CPM package: design references, assets, vendored-file notices.
ALLOWED_ORPHANS = [
    "prithvi-web/cinematic-city-blender",  # tools/matchmove: rewritten photo solve and lighting notes
    "google/gnm head v4",  # tools/uncanny_head: offline input, never committed or shipped
    "microsoft/david",  # tools/uncanny_head: offline normal model, never committed or shipped
    "google-ai-edge/mediapipe",  # tools/uncanny_head: offline landmark model, never committed or shipped
    "pluh inc. godot 4 vfx",
    "makehuman mpfb2",
    "tokisangames/terrain3d",
    "zylann/godot_voxel",
    "hexgrad/kokoro-82m",  # Item 215: model weights downloaded on demand, never shipped
    "mirli-ai/soundbox",  # Item 215: design reference only
    "stabilityai/stable-audio-open-1.0",  # Item 217: local-only experiment, weights never committed or shipped
    "donchitos/claude-code-game-studios",  # Item 222: design reference only (brief -> slice flow)
    "landelare/ue5coro",  # Item 221: coroutine design reference only
    "nvidia/audio2face-3d-sdk",  # Item 221: algorithm reference for the offline A2F bake, no code
    "nvidia/audio2face-3d-v2.3-mark",  # Item 221: weights on demand, local cache only
    "nvidia/audio2face-3d-v3.0",  # Item 225: gated weights, local cache only
    "nvidia/audio2emotion-v2.2",  # Item 225: gated weights, local cache only, Audio2Face input only
    "benpyton/proceduraldungeon",  # Item 229: modular room-door dungeon design reference only
    "aquanox/subsystembrowserplugin",  # Item 229: subsystem inspector design reference only
    "ace-step 1.5",  # Item 230: weights on demand, local cache only
    "ace-music/acestep.cpp",  # Item 230: BGM runtime built in the model cache, never linked into the engine
    "nvidia/game-agent-sdk",  # Item 230: design reference only
    "openmoss-team/moss-soundeffect-v2.0",  # Phase G3-b: weights on demand, offline textures only
    "funaudiollm/cosyvoice",  # G3-c pack:tts-ko, local model cache only
    "shivammehta25/matcha-tts",  # G3-c pack:tts-ko, local model cache only
    "qwenlm/qwen3-tts",  # G3-c pack:tts-ko, local model cache only
    "kresnik/wav2vec2-large-xlsr-korean",  # G3-c pack:tts-ko, local model cache only
    "pack:tts-ko",  # G3-c pack:tts-ko, local model cache only
    "nv-tlabs/kimodo",  # Phase H-c pack:motion, local model cache only
    "nvidia/kimodo-soma-rp-v1.2",  # Phase H-c pack:motion weights, local model cache only
    "pack:motion",  # Phase H-c pack:motion Python venv, local model cache only
    "meta-llama/meta-llama-3-8b-instruct",  # Phase H-c2 official text encoder base, gated, local cache only
    "mcgill-nlp/llm2vec-meta-llama-3-8b-instruct-mntp",  # Phase H-c2 LoRA adapters, local model cache only
    "bitsandbytes 0.51.0",  # Phase H-c2 optional CPU quantization, model cache venv only
    "notofonts/noto-cjk",  # Phase I-3: OFL 1.1 font file committed under assets/fonts, not a CMake dependency
    "vast-ai-research/unirig",  # Phase I-1: optional pack, local cache only
    "maria-korosteleva/garmentcode",  # Phase I-1: optional pack, local cache only
    "microsoft/trellis",  # Phase I-1: optional pack, local cache only
    "facebookresearch/dinov2",  # Phase I-1: optional pack, local cache only
    "maxtirerror/flexicubes",  # Phase I-1: optional pack, local cache only
    "pack:autorig",  # Phase I-1: optional pack, local cache only
    "rare-works/game-assets",  # dev-time MCP run by uvx from .mcp.json, never linked or shipped
]


@dataclass(frozen=True)
class Dep:
    name: str
    repo: str  # owner/repo, lowercase; may be empty

    def keys(self) -> list[str]:
        keys = [self.name.lower()]
        if self.repo:
            keys += [self.repo, self.repo.split("/", 1)[1]]
        return keys


@dataclass(frozen=True)
class Notice:
    heading: str
    body: str


def parse_dependencies(cmake_text: str) -> list[Dep]:
    deps: list[Dep] = []
    for block in re.findall(r"CPMAddPackage\s*\((.*?)\)", cmake_text, flags=re.S):
        name = re.search(r"\bNAME\s+([\w.+-]+)", block)
        if not name:
            continue
        repo = re.search(r"\bGITHUB_REPOSITORY\s+([\w.-]+/[\w.-]+)", block)
        if not repo:  # Phase G4-b: the URL form
            repo = re.search(r"\bGIT_REPOSITORY\s+https://github\.com/([\w.-]+/[\w-]+)", block)
        deps.append(Dep(name.group(1), repo.group(1).lower() if repo else ""))
    return deps


def parse_notices(md_text: str) -> list[Notice]:
    notices: list[Notice] = []
    parts = re.split(r"^## (.+)$", md_text, flags=re.M)
    for i in range(1, len(parts), 2):
        notices.append(Notice(parts[i].strip(), parts[i + 1] if i + 1 < len(parts) else ""))
    return notices


def _mentions(heading: str, key: str) -> bool:
    return re.search(r"(?<![\w-])" + re.escape(key) + r"(?![\w-])", heading.lower()) is not None


def check(cmake_text: str, md_text: str) -> list[str]:
    deps = [d for d in parse_dependencies(cmake_text) if d.name.lower() not in EXEMPT]
    deps += [Dep(n, r) for n, r in EXTRA_REQUIRED]
    notices = parse_notices(md_text)
    problems: list[str] = []
    used: set[int] = set()
    for dep in deps:
        hits = [i for i, n in enumerate(notices) if any(_mentions(n.heading, k) for k in dep.keys())]
        if not hits:
            problems.append(f"missing notice: {dep.name} ({dep.repo or 'no repo'})")
            continue
        used.update(hits)
        body = notices[hits[0]].body
        if "```" not in body and "http" not in body:
            problems.append(f"notice without license text or URL: {notices[hits[0]].heading}")
    for i, n in enumerate(notices):
        if i in used:
            continue
        if not any(a in n.heading.lower() for a in ALLOWED_ORPHANS):
            problems.append(f"notice matches no dependency (stale or unlisted): {n.heading}")
    return problems


def self_test() -> int:
    cmake = """
    CPMAddPackage(
        NAME glm
        GITHUB_REPOSITORY g-truc/glm
        GIT_TAG 1.0.3
    )
    CPMAddPackage(NAME Catch2 GITHUB_REPOSITORY catchorg/Catch2 GIT_TAG v3)
    CPMAddPackage(NAME rvo2 GITHUB_REPOSITORY snape/RVO2 GIT_TAG v2.0.2)
    """
    good = (
        "# t\n\n## g-truc/glm 1.0.3 — MIT\n\n```text\nMIT\n```\n"
        "## snape/RVO2 v2.0.2 — Apache\n\n```text\nA\n```\n"
        "## shader-slang/slang — Apache\n\nhttps://x\n"
        "## simdjson/simdjson — Apache\n\nhttps://x\n"
        "## ycwdjb599-hub/ThreadFit — MIT\n\nhttps://x\n"
        "## hexgrad/misaki — Apache\n\nhttps://x\n"
        "## microsoft/DirectStorage — Apache\n\nhttps://x\n"
        "## GPUOpen-Effects/FidelityFX-FSR 1.0 — MIT\n\nhttps://x\n"
        "## thekesslereffect/groomlab — Apache\n\nhttps://x\n"
        "## baitouwuya/any-hair — Apache\n\nhttps://x\n"
        "## facebookresearch/MHR — Apache\n\nhttps://x\n"
        "## azakhary/humanoit — MIT\n\nhttps://x\n"
        "## dxu/wobble-fx — MIT\n\nhttps://x\n"
        "## paseriINU/reference-score — MIT\n\nhttps://x\n"
        "## EL4CTEO/blender-skills — MIT\n\nhttps://x\n"
        "## NVlabs/nanolize — Apache\n\nhttps://x\n"
        "## petergpt/cpp-3d-styles — MIT\n\nhttps://x\n"
        "## MengTo/Skills — MIT\n\nhttps://x\n"
        "## MakeHuman MPFB2 assets — CC0\n\nhttps://x\n"
    )
    cases = [
        ("complete", good, []),
        ("missing glm", good.replace("## g-truc/glm 1.0.3 — MIT", "## other"),
         ["missing notice: glm (g-truc/glm)", "notice matches no dependency (stale or unlisted): other"]),
        ("no text", good.replace("```text\nA\n```", "nothing"),
         ["notice without license text or URL: snape/RVO2 v2.0.2 — Apache"]),
        ("stale", good + "## removed/lib — MIT\n\n```text\nx\n```\n",
         ["notice matches no dependency (stale or unlisted): removed/lib — MIT"]),
        # "glm" must not match inside another word, and Catch2 stays exempt.
        ("word boundary", good.replace("g-truc/glm", "glmx"),
         ["missing notice: glm (g-truc/glm)", "notice matches no dependency (stale or unlisted): glmx 1.0.3 — MIT"]),
    ]
    failed = 0
    for label, md, want in cases:
        got = check(cmake, md)
        ok = got == want
        failed += not ok
        print(f"{'PASS' if ok else 'FAIL'} {label}" + ("" if ok else f": got {got}, want {want}"))
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    cmake_text = "\n".join((args.root / "cmake" / name).read_text(encoding="utf-8")
                           for name in ("Dependencies.cmake", "SteamAudio.cmake"))
    md_text = (args.root / "THIRD_PARTY_LICENSES.md").read_text(encoding="utf-8")
    problems = check(cmake_text, md_text)
    deps = parse_dependencies(cmake_text)
    print(f"dependencies: {len(deps)} CPM (+{len(EXTRA_REQUIRED)} extra, {len(EXEMPT)} exempt), "
          f"notices: {len(parse_notices(md_text))}")
    for p in problems:
        print(f"ERROR {p}")
    print("OK" if not problems else f"{len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
