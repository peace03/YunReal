# Item 215 (Phase E5): audio_gen measurements through the engine MCP tools only (release player built
# with YR_ENABLE_AUDIO_GEN=ON). One player session on a scratch scene under out/audio (git-ignored):
#   1. audio.gen_status, then the first audio.tts with download=true (on-demand model fetch + SHA-256)
#   2. TTS speed: 10 sentences x 3 runs x threads {1, 4, default}, cache off -> RTF = inference time / audio time
#   3. WAV gate confusion matrix: 20 normal clips (TTS 6, synth SFX 8, procedural SFX 6) and the same 20
#      with one injected fault each (silence, clip, over_level -> 60 defects). A fault goes into attempt 0
#      only, so the same call also measures regeneration (attempts until the gate passes, limit 3).
#   4. audio.verify_wav on every saved normal WAV (16-bit file on disk, independent of the in-memory gate)
#   5. cache: repeat 3 SFX + 1 TTS call with the cache on (cache_hit, ms)
#   python -P docs/experiments/phase_e5/tools/e5_audio_measure.py [--exe <player>] [--copy-to <dir>]
import argparse
import importlib.util
import json
import os
import shutil
import statistics
import time

HERE = os.path.dirname(os.path.abspath(__file__))
E5 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E5, "..", "..", ".."))
_spec = importlib.util.spec_from_file_location("quality_gate", os.path.join(REPO, "scripts", "quality_gate.py"))
qg = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(qg)

OUT = os.path.join(E5, "out", "audio")
SENTENCES = [
    "Hello, and welcome to the station.",
    "The door is locked. Find the red valve first.",
    "Power is back online in the machine room.",
    "Turn the wheel two full times to open the gate.",
    "Warning: pressure in the main line is too high.",
    "I can hear something moving behind the wall.",
    "The terminal will show you the last message from the crew.",
    "Stay close to the lights and do not run.",
    "We have twelve minutes before the next storm reaches the coast.",
    "Thank you. The water is safe to drink again, and the pumps are quiet.",
]
SFX = ["short retro laser", "coin pickup", "jump", "heavy explosion", "hit", "click", "chime", "whoosh"]
PROC = [("footsteps on concrete", 3), ("wind", 5), ("rain", 7), ("impact", 11), ("long wind low", 13), ("light rain", 17)]
FAULTS = ["silence", "clip", "over_level"]
VOICES = ["af_heart", "am_michael"]
THREADS = (1, 4, 0)  # 0 = ONNX Runtime default (one intra-op thread per physical core)


def scene_path():
    os.makedirs(OUT, exist_ok=True)
    p = os.path.join(OUT, "audio.yun.scene.json")
    with open(os.path.join(E5, "..", "phase_e4", "scenes", "e4_none.yun.scene.json"), encoding="utf-8") as f:
        d = json.load(f)
    d.pop("$schema", None)
    with open(p, "w", encoding="utf-8") as f:
        json.dump(d, f, indent=1)
    return os.path.relpath(p, REPO).replace("\\", "/")


def first(attempts):
    a = attempts[0]
    return {"injected": a.get("injected", ""), "raw_pass": a["raw"]["pass"], "final_pass": a["final_report"]["pass"], "pass": a["pass"],
            "raw_verdict": a["raw"]["verdict"], "final_verdict": a["final_report"]["verdict"]}


def clip_specs():
    specs = []
    for i, text in enumerate(SENTENCES[:6]):
        specs.append(("tts", f"tts_{i:02d}", {"text": text, "voice": VOICES[i % 2], "threads": 4}))
    for i, prompt in enumerate(SFX):
        specs.append(("sfx", f"sfx_{i:02d}", {"prompt": prompt, "seed": 100 + i}))
    for i, (prompt, seed) in enumerate(PROC):
        specs.append(("proc", f"proc_{i:02d}", {"prompt": prompt, "seed": seed}))
    return specs


def gen(s, kind, args):
    t0 = time.perf_counter()
    r = s.call("audio.tts" if kind == "tts" else "audio.generate_sfx", args)
    r["_ms"] = round((time.perf_counter() - t0) * 1000.0, 1)
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--copy-to", default=os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e5_shots", "audio"))
    a = ap.parse_args()
    res = {"exe": a.exe}
    s = qg.Session(a.exe, scene_path(), os.path.join(OUT, "player.log"), 640, 360)
    try:
        res["status_before"] = s.call("audio.gen_status", {})
        t0 = time.perf_counter()
        r = gen(s, "tts", {"text": SENTENCES[0], "download": True, "use_cache": False, "output_path": "first.wav"})
        res["first_tts"] = {"wall_ms": round((time.perf_counter() - t0) * 1000.0, 1), "downloaded": r["downloaded"],
                            "model_load_ms": r["model_load_ms"], "phonemes": r["phonemes"], "rtf": r["rtf"]}
        res["status_after"] = s.call("audio.gen_status", {})
        # 2. speed
        rows = []
        for threads in THREADS:
            for run in range(3):
                for i, text in enumerate(SENTENCES):
                    r = gen(s, "tts", {"text": text, "threads": threads, "use_cache": False, "max_attempts": 1})
                    rows.append({"threads": threads, "run": run, "sentence": i, "tokens": r["tokens"], "audio_s": r["audio_s"],
                                 "g2p_ms": r["g2p_ms"], "infer_ms": r["infer_ms"], "rtf": r["rtf"], "pass": r["pass"],
                                 "model_load_ms": r["model_load_ms"]})
        res["tts_runs"] = rows
        res["tts_summary"] = {}
        for threads in THREADS:
            rr = [x for x in rows if x["threads"] == threads and x["run"] > 0]  # run 0 = warm-up for this thread count
            rtf = sorted(x["rtf"] for x in rr)
            res["tts_summary"][str(threads)] = {"n": len(rr), "rtf_p50": round(statistics.median(rtf), 4), "rtf_max": round(rtf[-1], 4),
                                                "rtf_total": round(sum(x["infer_ms"] for x in rr) / 1000.0 / sum(x["audio_s"] for x in rr), 4),
                                                "g2p_ms_p50": round(statistics.median(x["g2p_ms"] for x in rr), 3),
                                                "gate_pass": sum(x["pass"] for x in rr)}
        # 3. confusion matrix + regeneration
        normal, faulty = [], []
        for kind, name, args in clip_specs():
            base = dict(args, use_cache=False, max_attempts=3)
            r = gen(s, kind, dict(base, output_path=f"{name}.wav"))
            normal.append({"name": name, "kind": kind, "args": args, "wav": os.path.join(OUT, f"{name}.wav"), "first": first(r["attempts"]),
                           "attempts": len(r["attempts"]), "pass": r["pass"], "ms": r["_ms"],
                           "loudness_lufs": r["attempts"][-1]["final_report"]["loudness_lufs"],
                           "true_peak_dbtp": r["attempts"][-1]["final_report"]["true_peak_dbtp"]})
            for fault in FAULTS:
                r = gen(s, kind, dict(base, inject_faults=[fault], output_path=f"{name}_{fault}_regen.wav"))
                faulty.append({"name": name, "kind": kind, "fault": fault, "first": first(r["attempts"]), "attempts": len(r["attempts"]),
                               "pass": r["pass"], "ms": r["_ms"]})
        tn = sum(n["first"]["pass"] for n in normal)
        tp = sum(not f["first"]["pass"] for f in faulty)
        res["gate"] = {"normal": normal, "faulty": faulty,
                       "confusion": {"true_negative": tn, "false_positive": len(normal) - tn, "true_positive": tp, "false_negative": len(faulty) - tp},
                       "by_fault": {flt: sum(not f["first"]["pass"] for f in faulty if f["fault"] == flt) for flt in FAULTS},
                       "regenerated_pass": sum(f["pass"] for f in faulty), "regen_attempts_max": max(f["attempts"] for f in faulty),
                       "normal_attempts_max": max(n["attempts"] for n in normal)}
        # 4. file-level verify
        res["verify_wav"] = []
        for n in normal:
            v = s.call("audio.verify_wav", {"path": f"{n['name']}.wav", "tonal": n["kind"] == "sfx" and n["args"]["prompt"] in ("coin pickup", "chime")})
            res["verify_wav"].append({"name": n["name"], "pass": v["pass"], "verdict": v["verdict"], "loudness_lufs": v["loudness_lufs"],
                                      "true_peak_dbtp": v["true_peak_dbtp"]})
        # 5. cache
        cache = []
        for kind, name, args in [clip_specs()[6], clip_specs()[9], clip_specs()[15], clip_specs()[0]]:
            for rep in range(2):
                r = gen(s, kind, dict(args, use_cache=True))
                cache.append({"name": name, "rep": rep, "cache_hit": r["cache_hit"], "ms": r["_ms"]})
        res["cache"] = cache
        res["status_end"] = s.call("audio.gen_status", {})
    finally:
        s.close()
    res["validation_errors"] = s.validation_errors()
    os.makedirs(os.path.join(E5, "results"), exist_ok=True)
    with open(os.path.join(E5, "results", "audio_measure.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1, ensure_ascii=False)
    if a.copy_to:
        os.makedirs(a.copy_to, exist_ok=True)
        for n in res["gate"]["normal"]:
            shutil.copyfile(n["wav"], os.path.join(a.copy_to, os.path.basename(n["wav"])))
    print(json.dumps({"tts": res["tts_summary"], "confusion": res["gate"]["confusion"], "by_fault": res["gate"]["by_fault"],
                      "regenerated_pass": res["gate"]["regenerated_pass"], "regen_attempts_max": res["gate"]["regen_attempts_max"],
                      "verify_pass": sum(v["pass"] for v in res["verify_wav"]), "cache": cache, "first_tts": res["first_tts"],
                      "validation_errors": res["validation_errors"]}, indent=1))


if __name__ == "__main__":
    main()
