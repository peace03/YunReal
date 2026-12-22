#!/usr/bin/env python3
"""F2-b: `yunreal setup --packs tts` -> engine audio.tts integration measurement (item 222).

Steps (release -DYR_ENABLE_AUDIO_GEN=ON player, default model cache):
  1. clean-cache tts, then engine audio.tts with download:false must fail (NotFound, nothing fetched)
  2. yunreal setup --packs tts (timed)
  3. engine audio.tts download:false: synthesises, downloads nothing, and leaves every `.sha256ok`
     stamp untouched (= it trusted the stamps written by setup and did not re-hash)
  4. corrupt one cached byte: `setup --verify` reports it, `setup` repairs it
Writes results/setup_engine.json.
"""
from __future__ import annotations

import importlib.util
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
_s = importlib.util.spec_from_file_location("quality_gate", os.path.join(REPO, "scripts", "quality_gate.py"))
qg = importlib.util.module_from_spec(_s)
_s.loader.exec_module(qg)
_y = importlib.util.spec_from_file_location("yunreal", os.path.join(REPO, "scripts", "yunreal.py"))
y = importlib.util.module_from_spec(_y)
_y.loader.exec_module(y)

SCENE = "samples/upsilon/upsilon_core.yun.scene.json"
OUT = os.path.join(HERE, "..", "results", "setup_engine.json")
TMP = os.path.join(REPO, "build", "phase_f2b")


def cli(*args):
    t0 = time.perf_counter()
    r = subprocess.run([sys.executable, "-P", os.path.join(REPO, "scripts", "yunreal.py"), "setup", *args],
                       capture_output=True, text=True)
    return {"args": list(args), "exit": r.returncode, "seconds": round(time.perf_counter() - t0, 3),
            "stdout_tail": r.stdout.strip().splitlines()[-2:], "stderr": r.stderr.strip()[:300]}


def stamps(pack):
    base = os.path.join(y.model_cache_root(), pack["install_dir"])
    out = {}
    for f in pack["files"]:
        p = os.path.join(base, *f["path"].split("/")) + ".sha256ok"
        if os.path.exists(p):
            out[f["path"]] = os.stat(p).st_mtime_ns
    return out


def tts(session, name):
    t0 = time.perf_counter()
    try:
        r = session.call("audio.tts", {"text": "The valve is open. Head to the terminal.", "download": False,
                                       "use_cache": False, "output_path": os.path.join(TMP, name)})
        return {"ok": True, "pass": r.get("pass"), "downloaded": r.get("downloaded"), "rtf": r.get("rtf"),
                "ms": round((time.perf_counter() - t0) * 1000, 1)}
    except RuntimeError as e:
        return {"ok": False, "error": str(e)[:240], "ms": round((time.perf_counter() - t0) * 1000, 1)}


def main():
    os.makedirs(TMP, exist_ok=True)
    pack = y.load_manifest()["packs"]["tts"]
    res = {"cache_root": "%LOCALAPPDATA%/YunReal/models", "steps": {}}
    res["steps"]["clean"] = cli("--clean-cache", "tts")
    s = qg.Session(qg.DEFAULT_EXE, SCENE, os.path.join(TMP, "player.log"))
    try:
        res["steps"]["engine_before_setup"] = tts(s, "before.wav")
        res["steps"]["setup"] = cli("--packs", "tts")
        before = stamps(pack)
        res["steps"]["engine_after_setup"] = tts(s, "after.wav")
        after = stamps(pack)
        res["steps"]["stamps_untouched"] = before == after and len(before) == 6
        res["steps"]["gen_status"] = s.call("audio.gen_status", {})
        res["validation_errors"] = s.validation_errors()
    finally:
        s.close()
    model = os.path.join(y.model_cache_root(), pack["install_dir"], "onnx", "model_quantized.onnx")
    with open(model, "r+b") as f:
        f.seek(1 << 20)
        b = f.read(1)
        f.seek(1 << 20)
        f.write(bytes([b[0] ^ 0xFF]))
    res["steps"]["verify_corrupt"] = cli("--verify", "--packs", "tts")
    res["steps"]["repair"] = cli("--packs", "tts")
    res["steps"]["verify_after_repair"] = cli("--verify", "--packs", "tts")
    for bad in (model + ".bad",):
        if os.path.exists(bad):
            os.remove(bad)
    text = json.dumps(res, indent=1, ensure_ascii=False)
    for var in ("LOCALAPPDATA", "USERPROFILE"):  # no user home paths in committed results
        if os.environ.get(var):
            text = text.replace(json.dumps(os.environ[var])[1:-1], "%" + var + "%")
    text = text.replace(json.dumps(REPO)[1:-1], "<repo>").replace(REPO.replace("\\", "/"), "<repo>")
    for var in ("LOCALAPPDATA", "USERPROFILE"):
        if os.environ.get(var):
            text = text.replace(os.environ[var].replace("\\", "/"), "%" + var + "%")
    with open(OUT, "w", encoding="utf-8") as f:
        f.write(text)
    print(json.dumps({k: (v if not isinstance(v, dict) else {kk: vv for kk, vv in v.items() if kk in ("ok", "exit", "seconds", "downloaded", "error", "pass")})
                      for k, v in res["steps"].items() if k != "gen_status"}, indent=1, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
