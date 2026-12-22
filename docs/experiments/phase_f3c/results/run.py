import dataclasses, json, os, shutil, subprocess, sys, time
sys.path.insert(0, sys.argv[1])
import bgm_gen as B

T = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_f3_shots", "bgm_hq_ab")
os.makedirs(os.path.join(OUT, "extra"), exist_ok=True)
MODELS = os.path.join(T, "models"); os.makedirs(MODELS, exist_ok=True)
pack = B.BgmGenerator().dir
for d in (pack, os.path.join(T, "dl")):
    for n in os.listdir(d):
        if n.endswith(".gguf") and not os.path.exists(os.path.join(MODELS, n)):
            os.link(os.path.join(d, n), os.path.join(MODELS, n))

SONGS = {
 "forest_calm": dict(bpm=90, key="D major", seed=1,
   old="calm forest exploration theme, soft strings, warm pads, gentle harp, ambient video game music",
   add="live chamber strings, acoustic concert harp, real acoustic instruments, natural room acoustics, detailed transients, rich harmonics, wide dynamic range, hi-fi studio recording"),
 "battle_drive": dict(bpm=140, key="E minor", seed=7,
   old="energetic battle theme, driving taiko drums, staccato strings, brass, video game music",
   add="live acoustic orchestra, real taiko ensemble, live brass section, natural concert hall acoustics, detailed transients, rich harmonics, wide dynamic range, hi-fi studio recording"),
}
XL = B.PRESETS["hq"]
MODELCFG = {
 "turbo": {},
 "sft": dict(XL, dit="acestep-v15-sft-BF16.gguf"),
 "xlsft": XL,
}
captured = {}
_norm = B.normalize
def norm(l, r, rate, t):
    captured["x"] = (list(l), list(r), rate)
    return _norm(l, r, rate, t)
B.normalize = norm

_run = subprocess.run
use_lm = False
lm_info = {}
def run(cmd, *a, **k):
    if use_lm and isinstance(cmd, list) and os.path.basename(cmd[0]).startswith("ace-synth"):
        rq = cmd[cmd.index("--request") + 1]
        req = json.load(open(rq, encoding="utf-8"))
        req["lm_model"] = "acestep-5Hz-lm-4B-Q8_0.gguf"
        json.dump(req, open(rq, "w", encoding="utf-8"))
        t0 = time.perf_counter()
        p = _run([cmd[0].replace("ace-synth", "ace-lm"), "--models", MODELS, "--request", rq], *a, **k)
        lm_info["lm_seconds"] = round(time.perf_counter() - t0, 2)
        out = rq[:-5] + "0.json"
        if p.returncode or not os.path.isfile(out):
            print("LM FAILED", p.returncode, p.stderr[-3000:]); return p
        done = json.load(open(out, encoding="utf-8"))
        lm_info["codes"] = len(done.get("audio_codes", "").split(","))
        req["audio_codes"] = done["audio_codes"]
        req["seed"] = req["seed"]
        json.dump(req, open(rq, "w", encoding="utf-8"))
    return _run(cmd, *a, **k)
B.subprocess.run = run

log_path = os.path.join(T, "runs.json")
log = json.load(open(log_path)) if os.path.exists(log_path) else {}

def go(song, name, model, prompt, lm=False, source="", mastered=None):
    global use_lm
    s = SONGS[song]
    use_lm = lm; lm_info.clear(); captured.clear()
    g = B.BgmGenerator(B.BgmConfig(**MODELCFG[model])); g.dir = MODELS
    text = s["old"] if prompt == "old" else s["old"] + ", " + s["add"]
    path = os.path.join(OUT, name + ".wav")
    assert not os.path.exists(path), path
    res = g.generate(B.BgmRequest(text, path, 30.0, s["bpm"], s["key"], s["seed"], source=source))
    d = dataclasses.asdict(res); d.update(model=model, prompt=prompt, lm=lm, **lm_info)
    log[os.path.relpath(path, OUT)] = d
    print(song, os.path.basename(name), res.status, res.message[-1500:], res.generate_seconds, res.vram_peak_mib, res.loudness_lufs, flush=True)
    if mastered and res.status == "ok":
        l, r, rate = captured["x"]
        t0 = time.perf_counter()
        lufs, peak = B.master(l, r, rate, -16.0)
        B.write_wav16(os.path.join(OUT, mastered + ".wav"), l, r, rate)
        log[mastered.replace("/", os.sep) + ".wav"] = dict(d, mastered=True, loudness_lufs=round(lufs, 2), peak_dbfs=round(peak, 2), master_seconds=round(time.perf_counter() - t0, 2))
    json.dump(log, open(log_path, "w"), indent=1)

what = sys.argv[2]
for song in SONGS:
    base = os.path.join(os.path.dirname(OUT), "bgm", song + ".wav")
    main = os.path.join(OUT, song + "_turbo_existing.wav")
    if what == "turbo":
        shutil.copy2(base, main)
        go(song, f"extra/{song}_turbo_oldprompt_repro", "turbo", "old", mastered=f"extra/{song}_turbo_oldprompt_master")
        go(song, f"extra/{song}_turbo_newprompt", "turbo", "new")
    elif what == "sft":
        go(song, f"extra/{song}_sft2b_newprompt", "sft", "new")
    elif what == "xl":
        go(song, f"{song}_hq_raw", "xlsft", "new", mastered=f"{song}_hq_master")
        go(song, f"extra/{song}_xlsft_oldprompt", "xlsft", "old")
    elif what == "lm":
        go(song, f"extra/{song}_xlsft_lm4b_newprompt", "xlsft", "new", lm=True)
    elif what == "cover":
        go(song, f"extra/{song}_xlsft_keepmelody", "xlsft", "new", source=base)
