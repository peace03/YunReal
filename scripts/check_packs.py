#!/usr/bin/env python3
"""Pack manifest check (item 222, Phase F2-b).

1. packs/packs.json passes the schema rules (scripts/yunreal.py validate_manifest).
2. Every available pack whose `engine.cache_mirror` names a C++ file pins the same files there
   (path, URL, SHA-256, size): today pack:tts == yr_audio_gen kokoro_model_spec() in model_cache.cpp,
   so `yunreal setup` and the engine's own on-demand download can never drift apart.
3. No model weight file is tracked by Git (extensions below, any size) and no file > 20 MB at all.

  python -P scripts/check_packs.py        exit 0 ok, 1 findings
"""
from __future__ import annotations

import importlib.util
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("yunreal", os.path.join(HERE, "yunreal.py"))
y = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(y)

WEIGHT_EXT = (".onnx", ".safetensors", ".ckpt", ".pt", ".pth", ".gguf", ".bin", ".npz", ".h5", ".tflite", ".pb")
WEIGHT_ALLOW = ()  # repo-relative paths allowed despite the extension (none today)
MAX_TRACKED_BYTES = 20 * 1024 * 1024


def cpp_mirror_files(cpp_path):
    """Pinned files of the C++ ModelSpec builders in model_cache.cpp: {path: (url, sha, size)}."""
    src = open(cpp_path, encoding="utf-8").read()
    consts = dict(re.findall(r'constexpr const char\* (k\w+) = "([^"]+)";', src))
    out = {}
    for path, const, rel, sha, size in re.findall(
            r's\.files\.push_back\(\{"([^"]+)",\s*std::string\((k\w+)\)\s*\+\s*"([^"]+)",\s*"([0-9a-f]{64})",\s*(\d+)\}\)', src):
        out[path] = (consts[const] + rel, sha, int(size))
    voice_block = re.search(r"kVoiceSha\s*=\s*\{(.*?)\};", src, re.S)
    size_m = re.search(r'"voices/" \+ name \+ "\.bin", std::string\((k\w+)\) \+ "voices/" \+ name \+ "\.bin", sha, (\d+)\}', src)
    if voice_block and size_m:
        for name, sha in re.findall(r'\{"(\w+)",\s*"([0-9a-f]{64})"\}', voice_block.group(1)):
            out[f"voices/{name}.bin"] = (f"{consts[size_m.group(1)]}voices/{name}.bin", sha, int(size_m.group(2)))
    return out


def check_mirror(manifest):
    findings = []
    for pid, p in manifest["packs"].items():
        mirror = (p.get("engine") or {}).get("cache_mirror")
        if not mirror or p["status"] != "available":
            continue
        cpp = cpp_mirror_files(os.path.join(y.REPO, mirror))
        if not cpp:
            findings.append(f"{pid}: no pinned files parsed from {mirror}")
            continue
        mine = {f["path"]: (f["url"], f["sha256"], f["size"]) for f in p["files"]}
        for path in sorted(set(cpp) | set(mine)):
            if path not in mine:
                findings.append(f"{pid}: {path} pinned in {mirror} but not in packs.json")
            elif path not in cpp:
                findings.append(f"{pid}: {path} in packs.json but not pinned in {mirror}")
            else:
                (cu, cs, cz), (mu, ms, mz) = cpp[path], mine[path]
                if cu != mu or cs != ms or (cz and cz != mz):
                    findings.append(f"{pid}: {path} differs from {mirror} (url/sha256/size)")
    return findings


def check_git_weights():
    r = subprocess.run(["git", "ls-files", "-z"], cwd=y.REPO, capture_output=True)
    if r.returncode != 0:
        return ["git ls-files failed"]
    findings = []
    for rel in r.stdout.decode("utf-8", "replace").split("\0"):
        if not rel:
            continue
        low = rel.lower()
        full = os.path.join(y.REPO, rel)
        if low.endswith(WEIGHT_EXT) and rel not in WEIGHT_ALLOW:
            findings.append(f"weight-like file tracked by Git: {rel}")
        elif os.path.isfile(full) and os.path.getsize(full) > MAX_TRACKED_BYTES:
            findings.append(f"file over {MAX_TRACKED_BYTES >> 20} MB tracked by Git: {rel}")
    return findings


def main():
    findings = []
    try:
        m = y.load_manifest()
    except y.SetupError as e:
        print(e)
        return 1
    findings += check_mirror(m)
    findings += check_git_weights()
    for f in findings:
        print(f)
    n_avail = sum(p["status"] == "available" for p in m["packs"].values())
    print(f"{len(m['packs'])} packs ({n_avail} available), {len(findings)} findings")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
