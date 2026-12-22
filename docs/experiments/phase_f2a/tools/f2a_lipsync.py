"""Item 221: lipsync experiment — Kokoro TTS lines -> fallback bake (facial.bake_lipsync, engine MCP)
and A2F-3D v2.3 bake (packs/lipsync/tools/a2f_bake.py, DirectML and CPU) -> comparison.

    python -P docs/experiments/phase_f2a/tools/f2a_lipsync.py --shapes <YR_F2A_DUMP_SHAPES file>

Needs the release yunreal_player built with YR_ENABLE_AUDIO_GEN (audio.tts) and the A2F model in the
local cache (packs/lipsync/README.md). WAVs / clips / npy land in docs/experiments/phase_f2a/out
(ignored by Git); the summary goes to docs/experiments/phase_f2a/results/lipsync.json.
"""

import argparse
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "phase_d1a", "tools"))
sys.path.insert(0, HERE)
from mcp_session import REPO, Session  # noqa: E402
from compare_lipsync import compare  # noqa: E402

F2A = os.path.join(REPO, "docs", "experiments", "phase_f2a")
OUT = os.path.join(F2A, "out", "lipsync")
A2F = os.path.join(REPO, "packs", "lipsync", "tools", "a2f_bake.py")

LINES = [
    {"id": "l1_neutral", "text": "Bring me the map before the storm breaks.", "voice": "af_heart", "emotion": "neutral", "a2f": []},
    {"id": "l2_joy", "text": "Who would move the blue boat at noon? We did!", "voice": "am_michael", "emotion": "joy",
     "a2f": ["joy=0.8"]},
    {"id": "l3_fear", "text": "Wait. Do you see that light? Keep it steady, please.", "voice": "af_heart", "emotion": "fear",
     "a2f": ["fear=0.7"]},
]


def run_compare(shapes: str, line_id: str) -> dict:
    class A:  # compare() arguments
        pass
    A.shapes = shapes
    A.a2f = os.path.join(OUT, line_id + ".a2f.npy")
    A.fallback = os.path.join(OUT, line_id + ".fallback.yfacial.json")
    A.spans = os.path.join(OUT, line_id + ".spans.json")
    A.wav = os.path.join(OUT, line_id + ".wav")
    A.fps = 30.0
    A.gap0_mm = 0.45
    return compare(A)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--shapes", required=True)
    ap.add_argument("--skip-cpu", action="store_true")
    ap.add_argument("--compare-only", action="store_true", help="recompute the comparison of an existing run")
    args = ap.parse_args()
    res = os.path.join(F2A, "results", "lipsync.json")
    if args.compare_only:
        summary = json.load(open(res, encoding="utf-8"))
        for ln in summary["lines"]:
            ln["compare"] = run_compare(args.shapes, ln["id"])
            print(ln["id"], {k: v for k, v in ln["compare"].items() if k != "gap_curves_mm"}, flush=True)
        json.dump(summary, open(res, "w", encoding="utf-8", newline="\n"), indent=1, ensure_ascii=False)
        return
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(os.path.join(F2A, "results"), exist_ok=True)
    summary = {"lines": []}
    s = Session("samples/skyline42/skyline42_f2a_face.yun.scene.json", width=640, height=360,
                log=os.path.join(F2A, "out", "lipsync_session.log"))
    try:
        for ln in LINES:
            wav = os.path.join(OUT, ln["id"] + ".wav")
            t0 = time.perf_counter()
            tts = s.call("audio.tts", text=ln["text"], voice=ln["voice"], output_path=wav, use_cache=False)  # cache hits return no phonemes
            ln["tts"] = {k: tts.get(k) for k in ("phonemes", "audio_s", "infer_ms", "rtf", "pass", "cache_hit")}
            ln["tts"]["wall_ms"] = (time.perf_counter() - t0) * 1e3
            fb = s.call("facial.bake_lipsync", wav=wav, phonemes=tts["phonemes"],
                        output_path=os.path.join(OUT, ln["id"] + ".fallback.yfacial.json"),
                        emotion=ln["emotion"], emotion_strength=0.6 if ln["emotion"] != "neutral" else 0.0)
            json.dump(fb["spans"], open(os.path.join(OUT, ln["id"] + ".spans.json"), "w", encoding="utf-8"))
            ln["fallback"] = {k: fb[k] for k in ("duration_s", "tracks", "keys", "phonemes", "pauses", "align_ms", "bake_ms")}
            ln["fallback"]["ms_per_audio_s"] = (fb["align_ms"] + fb["bake_ms"]) / max(1e-6, tts["audio_s"])
            print(ln["id"], ln["tts"], ln["fallback"], flush=True)
    finally:
        s.close()
    for ln in LINES:
        wav = os.path.join(OUT, ln["id"] + ".wav")
        for prov in ["dml"] + ([] if args.skip_cpu else ["cpu"]):
            rep = os.path.join(OUT, f"{ln['id']}.a2f_{prov}.report.json")
            cmd = [sys.executable, A2F, "--wav", wav, "--out", os.path.join(OUT, ln["id"] + ".a2f.yfacial.json"),
                   "--provider", prov, "--frames-npy", os.path.join(OUT, ln["id"] + ".a2f.npy"), "--report", rep]
            for e in ln["a2f"]:
                cmd += ["--emotion", e]
            subprocess.run(cmd, check=True, cwd=REPO)
            ln["a2f_" + prov] = json.load(open(rep, encoding="utf-8"))
            print(ln["id"], prov, ln["a2f_" + prov], flush=True)

        ln["compare"] = run_compare(args.shapes, ln["id"])
        print(ln["id"], {k: v for k, v in ln["compare"].items() if k != "gap_curves_mm"}, flush=True)
        summary["lines"].append(ln)
    with open(res, "w", encoding="utf-8", newline="\n") as f:
        json.dump(summary, f, indent=1, ensure_ascii=False)


if __name__ == "__main__":
    main()
