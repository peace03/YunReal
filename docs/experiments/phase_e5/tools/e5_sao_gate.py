# Item 217 (Phase E5 follow-up): judges the local Stable Audio Open 1.0 samples (e5_sao_generate.py) with
# the E5 WAV gate through the engine MCP tool audio.verify_wav (release player built with
# YR_ENABLE_AUDIO_GEN=ON), next to the 15 procedural recipes rendered by audio.generate_sfx in the same
# session with the same seeds. The tonal flag follows the recipe keyword table (the flag generate_sfx
# applies to its own gate). Reads gen_full.json and gen_fit.json (both --window runs), writes
# results/sao_measure.json and copies one listening WAV per recipe and window (seed 11, peak-normalised,
# as ml_<window>_<recipe>.wav) into the E5 listening folder; existing files are never overwritten.
#   python -P docs/experiments/phase_e5/tools/e5_sao_gate.py [--exe <player>] [--copy-to <dir>]
import argparse
import importlib.util
import json
import os
import shutil
import time

HERE = os.path.dirname(os.path.abspath(__file__))
E5 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(E5, "..", "..", ".."))
_spec = importlib.util.spec_from_file_location("quality_gate", os.path.join(REPO, "scripts", "quality_gate.py"))
qg = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(qg)

OUT = os.path.join(E5, "out", "audio_ml")
# Recipe -> (procedural prompt keyword, tonal) from engine/audio_gen/src/sfx.cpp sfx_keywords().
RECIPES = {
    "laser": ("laser", True), "coin": ("coin", True), "jump": ("jump", True), "powerup": ("power up", True),
    "explosion": ("explosion", False), "hit": ("hit", False), "click": ("click", True), "beep": ("beep", True),
    "alarm": ("alarm", True), "whoosh": ("whoosh", False), "chime": ("chime", True), "footstep": ("footstep", False),
    "wind": ("wind", False), "rain": ("rain", False), "impact": ("impact", False),
}
KEYS = ("pass", "failures", "loudness_lufs", "true_peak_dbtp", "peak_dbfs", "silent_share", "overs", "flat_runs",
        "clicks", "dc_offset", "spectral_flatness", "duration_s")


def scene_path():
    p = os.path.join(OUT, "audio_ml.yun.scene.json")
    with open(os.path.join(E5, "..", "phase_e4", "scenes", "e4_none.yun.scene.json"), encoding="utf-8") as f:
        d = json.load(f)
    d.pop("$schema", None)
    with open(p, "w", encoding="utf-8") as f:
        json.dump(d, f, indent=1)
    return os.path.relpath(p, REPO).replace("\\", "/")


def verify(s, name, tonal):
    v = s.call("audio.verify_wav", {"path": name, "tonal": tonal})
    return {k: v.get(k) for k in KEYS}


def rate(rows, key):
    return {"pass": sum(r[key]["pass"] for r in rows), "n": len(rows)}


def fail_codes(rows, key):
    out = {}
    for r in rows:
        for c in r[key]["failures"] or []:
            out[c] = out.get(c, 0) + 1
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--copy-to", default=os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e5_shots", "audio"))
    a = ap.parse_args()
    gens = {}
    for w in ("full", "fit"):
        with open(os.path.join(OUT, f"gen_{w}.json"), encoding="utf-8") as f:
            gens[w] = json.load(f)
    s = qg.Session(a.exe, scene_path(), os.path.join(OUT, "player.log"), 640, 360)
    ml, proc = [], []
    try:
        for w, g in ((w, g) for w, gen in gens.items() for g in gen["samples"]):
            _, tonal = RECIPES[g["recipe"]]
            row = {"window": w, "name": g["name"], "recipe": g["recipe"], "seed": g["seed"], "tonal": tonal, "gen_s": g["gen_s"],
                   "seconds": g["seconds"]}
            row["raw"] = verify(s, f"raw_{g['name']}.wav", tonal)
            row["norm"] = verify(s, f"norm_{g['name']}.wav", tonal)
            row["raw_untonal"] = verify(s, f"raw_{g['name']}.wav", False) if tonal else row["raw"]
            ml.append(row)
        for i, (recipe, (kw, tonal)) in enumerate(RECIPES.items()):
            for seed in (11, 23):
                name = f"proc_{i:02d}_{recipe}_s{seed}.wav"
                t0 = time.perf_counter()
                r = s.call("audio.generate_sfx", {"prompt": kw, "seed": seed, "output_path": name, "max_attempts": 1,
                                                  "use_cache": False})
                ms = (time.perf_counter() - t0) * 1000.0
                proc.append({"name": name, "recipe": recipe, "seed": seed, "tonal": tonal, "ms": round(ms, 1),
                             "seconds": r["seconds"], "first_try_pass": r["pass"], "file": verify(s, name, tonal)})
    finally:
        s.close()
    res = {"exe": a.exe, "generate": {w: {k: v for k, v in g.items() if k != "samples"} for w, g in gens.items()},
           "ml": ml, "procedural": proc,
           "validation_errors": s.validation_errors()}
    res["summary"] = {}
    for w in gens:
        rows = [r for r in ml if r["window"] == w]
        res["summary"][f"ml_{w}"] = {
            "raw": rate(rows, "raw"), "raw_fail_codes": fail_codes(rows, "raw"), "raw_untonal": rate(rows, "raw_untonal"),
            "norm": rate(rows, "norm"), "norm_fail_codes": fail_codes(rows, "norm")}
    res["summary"].update({
        "proc_first_try": {"pass": sum(p["first_try_pass"] for p in proc), "n": len(proc)},
        "proc_file": rate(proc, "file"), "proc_file_fail_codes": fail_codes(proc, "file"),
        "proc_ms_total": round(sum(p["ms"] for p in proc), 1),
        "proc_audio_s_total": round(sum(p["seconds"] for p in proc), 2),
    })
    os.makedirs(os.path.join(E5, "results"), exist_ok=True)
    with open(os.path.join(E5, "results", "sao_measure.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1, ensure_ascii=False)
    if a.copy_to:
        os.makedirs(a.copy_to, exist_ok=True)
        for w, g in ((w, g) for w, gen in gens.items() for g in gen["samples"] if g["seed"] == 11):
            dst = os.path.join(a.copy_to, f"ml_{w}_{g['recipe']}.wav")
            if os.path.exists(dst):
                raise SystemExit(f"refusing to overwrite {dst}")
            shutil.copyfile(os.path.join(OUT, f"norm_{g['name']}.wav"), dst)
        for w in gens:  # 10 s rain at 25 / 50 / 100 steps (raw output)
            for steps in (25, 50, 100):
                src = os.path.join(OUT, f"sweep_{w}_rain10s_{steps}steps.wav")
                dst = os.path.join(a.copy_to, f"ml_sweep_{w}_rain10s_{steps}steps.wav")
                if os.path.exists(dst):
                    raise SystemExit(f"refusing to overwrite {dst}")
                shutil.copyfile(src, dst)
    print(json.dumps(res["summary"], indent=1))


if __name__ == "__main__":
    main()
