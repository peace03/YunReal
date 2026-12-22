# Item 226: the v21 flag through the engine MCP tools (release player with YR_ENABLE_AUDIO_GEN=ON):
# audio.generate_sfx version 2 with and without v21, audio.modal_impact with a bench. Prints JSON.
#   python -P docs/experiments/phase_f1b/tools/f1b_mcp_check.py
import importlib.util
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
F1B = os.path.dirname(HERE)
spec = importlib.util.spec_from_file_location("f1m", os.path.join(F1B, "..", "phase_f1", "tools", "f1_measure.py"))
f1m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(f1m)

exe = os.path.join(f1m.REPO, "build", "windows-msvc-release", "apps", "yunreal_player", "yunreal_player.exe")
s = f1m.session(exe)
out = {}
try:
    for v21 in (False, True):
        r = s.call("audio.generate_sfx", {"prompt": "hit", "seed": 1, "version": 2, "v21": v21, "use_cache": False})
        m = s.call("audio.modal_impact", {"material": "metal", "impulse": 8, "speed": 3, "v21": v21, "bench_runs": 1000})
        out["v21" if v21 else "v2"] = {"hit_pass": r["pass"], "generate_ms": r["generate_ms"], "metal_p50_ms": m["bench"]["p50_ms"],
                                       "metal_p99_ms": m["bench"]["p99_ms"], "metal_modes": m["modes"]}
    # Generation time of every v2 preset x 5 seeds, as F1 measured it (client round trip and engine generate_ms).
    presets = s.call("audio.gen_status", {})["sfx_v2_presets"]
    for v21 in (False, True):
        client, engine, passed = [], [], 0
        for name in presets:
            for seed in f1m.SEEDS:
                r, ms = f1m.timed(s, "audio.generate_sfx", {"prompt": name.replace("_", " "), "seed": seed, "version": 2, "v21": v21, "use_cache": False})
                client.append(ms)
                engine.append(r["generate_ms"])
                passed += r["pass"]
        out["v21" if v21 else "v2"].update({"clips": len(client), "passed": passed, "client_p50_ms": f1m.pct(client, 0.5),
                                            "engine_p50_ms": f1m.pct(engine, 0.5), "engine_p99_ms": f1m.pct(engine, 0.99)})
    out["validation_errors"] = s.validation_errors()
finally:
    s.close()
print(json.dumps(out))
os.makedirs(os.path.join(F1B, "results"), exist_ok=True)
with open(os.path.join(F1B, "results", "mcp_check.json"), "w", encoding="utf-8") as f:
    json.dump(out, f, indent=1)
