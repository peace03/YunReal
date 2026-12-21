# Item 219 (Phase F1): procedural SFX v2 measurements through the engine MCP tools only (release player
# built with YR_ENABLE_AUDIO_GEN=ON). One player session on a scratch scene under out/ (git-ignored).
#   fit      audio.modal_fit per material (dense physical reference -> compact table, Analysis-by-Synthesis);
#            writes the fitted presets to engine/audio_gen/presets/materials (rebuild to embed them) and
#            the reference / fitted renders for the round-trip error.
#   measure  1. v1 (15 recipes) and v2 (all presets) x seeds: gate (first attempt and final), client and
#               engine generation ms, saved 16-bit WAVs
#            2. audio.modal_impact bench per material x mode count (one-shot synthesis ms p50 / p99)
#            3. modal impacts across impulse / mass for listening
#   debug    renders each layer of the named presets alone and runs audio.verify_wav on it
#   python -P docs/experiments/phase_f1/tools/f1_measure.py measure [--exe <player>] [--copy-to <dir>]
import argparse
import importlib.util
import json
import os
import shutil
import statistics
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
F1 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(F1, "..", "..", ".."))
_spec = importlib.util.spec_from_file_location("quality_gate", os.path.join(REPO, "scripts", "quality_gate.py"))
qg = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(qg)

OUT = os.path.join(F1, "out")
RESULTS = os.path.join(F1, "results")
V1 = ["laser", "coin", "jump", "power", "explosion", "hit", "click", "beep", "alarm", "whoosh", "chime", "footstep", "wind", "rain", "impact"]
SEEDS = [1, 2, 3, 4, 5]
MATERIALS = ["metal", "glass", "stone", "wood", "concrete", "casing", "bell_bar"]


def scene_path():
    os.makedirs(OUT, exist_ok=True)
    p = os.path.join(OUT, "f1.yun.scene.json")
    with open(os.path.join(F1, "..", "phase_e4", "scenes", "e4_none.yun.scene.json"), encoding="utf-8") as f:
        d = json.load(f)
    d.pop("$schema", None)
    with open(p, "w", encoding="utf-8") as f:
        json.dump(d, f, indent=1)
    return os.path.relpath(p, REPO).replace("\\", "/")


def session(exe):
    return qg.Session(exe, scene_path(), os.path.join(OUT, "player.log"), 640, 360)


def timed(s, tool, args):
    t0 = time.perf_counter()
    r = s.call(tool, args)
    return r, (time.perf_counter() - t0) * 1000.0


def pct(xs, q):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(q * (len(xs) - 1))))]


def cmd_fit(s, a):
    out = {}
    for m in MATERIALS:
        r = s.call("audio.modal_fit", {"material": m, "reference_modes": a.reference_modes, "max_modes": a.max_modes, "seconds": 2.0,
                                       "reference_wav": f"fit/{m}_reference.wav", "fitted_wav": f"fit/{m}_fitted.wav"})
        path = os.path.join(REPO, "engine", "audio_gen", "presets", "materials", m + ".json")
        mat = json.loads(r["json"])
        table = mat.pop("table")  # one mode per line keeps the preset at a few KB and diff-friendly
        rows = ",\n".join("  " + json.dumps(t, separators=(",", ":")) for t in table)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(mat, indent=1)[:-2] + ',\n "table": [\n' + rows + "\n ]\n}\n")
        out[m] = {k: r[k] for k in ("reference_modes", "fitted_modes", "reference_ms", "fit_ms")}
        out[m]["json_bytes"] = os.path.getsize(path)
        print(m, out[m])
    with open(os.path.join(RESULTS, "modal_fit.json"), "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1)


def cmd_debug(s, a):
    for name in a.presets:
        st = s.call("audio.generate_sfx", {"version": 2, "prompt": name, "seed": 1, "max_attempts": 1, "use_cache": False})
        preset = st["preset"]
        print(name, "whole:", st["attempts"][0]["raw"]["failures"], st["attempts"][0]["final_report"]["failures"])
        fx = preset.get("fx") or {}
        variants = {"no_fx": {}, **{k: {kk: vv for kk, vv in fx.items() if kk == k or not kk.startswith(k[:4])} for k in ("drive", "subharmonic")}}
        variants["compress_only"] = {k: v for k, v in fx.items() if k.startswith("comp") or k.startswith("xover")}
        variants["room_only"] = {k: v for k, v in fx.items() if k.startswith("room")}
        for tag, f in variants.items():
            p = dict(preset)
            p["fx"] = f
            r = s.call("audio.generate_sfx", {"version": 2, "preset": p, "seed": 1, "max_attempts": 1, "use_cache": False})
            at = r["attempts"][0]
            print(f"  fx {tag}: raw {at['raw']['failures']} final {at['final_report']['failures']} clicks {at['final_report']['clicks']}")
        for i, layer in enumerate(preset["layers"]):
            p = dict(preset)
            p["layers"] = [layer]
            p["fx"] = {}
            wav = f"debug/{name}_{i}_{layer['type']}.wav"
            r = s.call("audio.generate_sfx", {"version": 2, "preset": p, "seed": 1, "max_attempts": 1, "use_cache": False, "output_path": wav})
            at = r["attempts"][0]
            print(f"  layer {i} {layer['type']}: raw {at['raw']['failures']} final {at['final_report']['failures']} clicks {at['final_report']['clicks']}")


def cmd_bench(s, a):
    for m in MATERIALS:
        row = []
        for modes in (0, 32, 64, 128):
            r = s.call("audio.modal_impact", {"material": m, "impulse": 8, "speed": 3, "modes": modes, "bench_runs": a.bench_runs})
            b = r["bench"]
            row.append(f"{modes or 'def'}:{r['modes']}m {b['p50_ms']:.3f}/{b['p99_ms']:.3f} ev {b['event_p50_ms']:.4f}/{b['event_p99_ms']:.4f}")
        print(f"{m:9s}", "  ".join(row))


def gate_row(r, ms):
    first = r["attempts"][0]
    fin = r["attempts"][-1]["final_report"]
    return {"pass": r["pass"], "first_pass": first["pass"], "attempts": len(r["attempts"]), "client_ms": round(ms, 2),
            "engine_ms": r.get("generate_ms"), "seconds": r["seconds"], "failures_first": first["raw"]["failures"] + first["final_report"]["failures"],
            "lufs": fin["loudness_lufs"], "true_peak_dbtp": fin["true_peak_dbtp"], "flatness": fin["spectral_flatness"], "clicks": fin["clicks"],
            "flat_runs": fin["flat_runs"], "overs": fin["overs"], "silent_share": fin["silent_share"]}


def cmd_measure(s, a):
    status = s.call("audio.gen_status")
    presets = status["sfx_v2_presets"]
    res = {"v1": {}, "v2": {}, "modal_bench": {}, "modal_clips": {}}
    # Warm both paths (first call pays the preset parse / page-in).
    s.call("audio.generate_sfx", {"prompt": "coin", "use_cache": False})
    s.call("audio.generate_sfx", {"version": 2, "prompt": "coin", "use_cache": False})
    for name in V1:
        for seed in SEEDS:
            r, ms = timed(s, "audio.generate_sfx", {"prompt": name, "seed": seed, "use_cache": False, "output_path": f"wav/v1_{r_name(name)}_s{seed}.wav"})
            res["v1"].setdefault(r_name(name), []).append(gate_row(r, ms))
    for name in presets:
        kw = PRESET_KEYWORD.get(name, name)
        for seed in SEEDS:
            r, ms = timed(s, "audio.generate_sfx", {"version": 2, "prompt": kw, "seed": seed, "use_cache": False, "output_path": f"wav/v2_{name}_s{seed}.wav"})
            assert r["preset"]["name"] == name, (name, r["preset"]["name"])
            res["v2"].setdefault(name, []).append(gate_row(r, ms))
    for m in MATERIALS:
        for modes in (0, 32, 64, 128):
            r = s.call("audio.modal_impact", {"material": m, "impulse": 8, "speed": 3, "modes": modes, "bench_runs": a.bench_runs})
            res["modal_bench"][f"{m}/{modes or 'default'}"] = {"modes": r["modes"], "seconds": r["seconds"], "p50_ms": r["bench"]["p50_ms"],
                                                               "p99_ms": r["bench"]["p99_ms"], "max_ms": r["bench"]["max_ms"], "avx2": r["avx2"],
                                                               "event_p50_ms": r["bench"]["event_p50_ms"], "event_p99_ms": r["bench"]["event_p99_ms"],
                                                               "block512_p50_ms": r["bench"]["block512_p50_ms"], "block512_p99_ms": r["bench"]["block512_p99_ms"],
                                                               "gate_pass": r["gate"]["pass"], "contact_ms": r["contact_ms"]}
            print("bench", m, modes, res["modal_bench"][f"{m}/{modes or 'default'}"])
        for tag, imp, mass, speed in (("soft", 1.0, 0.0, 0.8), ("hard", 40.0, 0.0, 6.0), ("heavy", 25.0, 30.0, 3.0), ("light", 3.0, 0.05, 3.0)):
            r = s.call("audio.modal_impact", {"material": m, "impulse": imp, "mass": mass, "speed": speed, "seed": 3, "output_path": f"wav/modal_{m}_{tag}.wav"})
            res["modal_clips"][f"{m}/{tag}"] = {"modes": r["modes"], "seconds": r["seconds"], "contact_ms": r["contact_ms"], "lowest_hz": r["lowest_hz"],
                                                "strength": r["strength"], "gate_pass": r["gate"]["pass"], "render_ms": r["render_ms"]}
    res["validation_errors"] = s.validation_errors()
    summarise(res)
    with open(os.path.join(RESULTS, "f1_measure.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    if a.copy_to:
        os.makedirs(a.copy_to, exist_ok=True)
        src = os.path.join(OUT, "wav")
        for fn in os.listdir(src):
            shutil.copy2(os.path.join(src, fn), os.path.join(a.copy_to, fn))
        print("copied to", a.copy_to)


def r_name(v1_keyword):
    return {"power": "powerup"}.get(v1_keyword, v1_keyword)


PRESET_KEYWORD = {"door_creak": "rusty door creak", "glass_break": "glass break", "casing_drop": "shell casing drop",
                  "hydraulic_door": "hydraulic door", "metal_scrape": "metal scrape", "powerup": "power up", "steam": "steam vent"}


def summarise(res):
    for ver in ("v1", "v2"):
        rows = [r for v in res[ver].values() for r in v]
        ms = [r["client_ms"] for r in rows]
        eng = [r["engine_ms"] for r in rows if r["engine_ms"] is not None]
        res[f"{ver}_summary"] = {"clips": len(rows), "pass": sum(r["pass"] for r in rows), "first_pass": sum(r["first_pass"] for r in rows),
                                 "client_ms_p50": round(statistics.median(ms), 2), "client_ms_p99": round(pct(ms, 0.99), 2),
                                 "client_ms_max": round(max(ms), 2),
                                 "engine_ms_p50": round(statistics.median(eng), 2) if eng else None,
                                 "engine_ms_max": round(max(eng), 2) if eng else None}
        print(ver, res[f"{ver}_summary"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["fit", "measure", "debug", "bench"])
    ap.add_argument("presets", nargs="*")
    ap.add_argument("--exe", default=qg.DEFAULT_EXE)
    ap.add_argument("--copy-to", default="")
    ap.add_argument("--bench-runs", type=int, default=300)
    ap.add_argument("--reference-modes", type=int, default=256)
    ap.add_argument("--max-modes", type=int, default=128)
    a = ap.parse_args()
    os.makedirs(RESULTS, exist_ok=True)
    s = session(a.exe)
    try:
        {"fit": cmd_fit, "measure": cmd_measure, "debug": cmd_debug, "bench": cmd_bench}[a.cmd](s, a)
    finally:
        s.close()


if __name__ == "__main__":
    sys.exit(main())
