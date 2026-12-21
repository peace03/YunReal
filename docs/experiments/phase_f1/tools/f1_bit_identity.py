# Item 219 (Phase F1): SFX v2 built in but unused = bit identical.
#   render  base (75af849, E5 + SAO) release player vs this item's release player (YR_ENABLE_AUDIO_GEN=ON: audio_gen
#           linked into the runtime, "modal" clip synthesizer registered, no scene uses it) and optionally an OFF
#           build. Same scenes / steps as phase_e5/tools/bit_identity.py (1080p lit, 48 frames, fresh session each).
#   audio   v1 generation (audio.generate_sfx without "version", 15 recipes x 3 seeds, no cache) and the procedural
#           impact clip (audio.preview_procedural proc:impact) from base vs new: PCM bytes compared.
# Outputs under out/ (git-ignored); results/bit_identity.json.
#   python -P docs/experiments/phase_f1/tools/f1_bit_identity.py --base <75af849 yunreal_player.exe> [--off <OFF exe>] [--skip-render]
import argparse
import importlib.util
import json
import os
import sys
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
F1 = os.path.dirname(HERE)
REPO = os.path.abspath(os.path.join(F1, "..", "..", ".."))


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


e5 = load("e5_bit", os.path.join(REPO, "docs", "experiments", "phase_e5", "tools", "bit_identity.py"))
e5.E5 = F1  # step files / logs under phase_f1/out
e5.OUT_REL = "docs/experiments/phase_f1/out/bitcap"
f1m = load("f1_measure", os.path.join(HERE, "f1_measure.py"))
qg = f1m.qg

V1 = ["laser", "coin", "jump", "power", "explosion", "hit", "click", "beep", "alarm", "whoosh", "chime", "footstep", "wind", "rain", "impact"]
IMPACT = ["proc:impact?strength=0.2&size=0.1&seed=1", "proc:impact?strength=0.9&size=0.7&seed=4"]


def pcm(path):
    with wave.open(path, "rb") as w:
        return w.getparams()[:3], w.readframes(w.getnframes())


def audio_run(tag, exe):
    s = f1m.session(exe)
    try:
        for name in V1:
            for seed in (1, 2, 3):
                s.call("audio.generate_sfx", {"prompt": name, "seed": seed, "use_cache": False, "output_path": f"bit/{tag}/v1_{name}_s{seed}.wav"})
        for i, clip in enumerate(IMPACT):
            s.call("audio.preview_procedural", {"clip": clip, "seconds": 1.0, "output_path": f"bit/{tag}/impact_{i}.wav"})
        return s.validation_errors()
    finally:
        s.close()


def audio_compare(base, new):
    errs = {"base": audio_run("base", base), "new": audio_run("new", new)}
    root = os.path.join(F1, "out", "bit")
    rows = []
    for fn in sorted(os.listdir(os.path.join(root, "base"))):
        pa, da = pcm(os.path.join(root, "base", fn))
        pb, db = pcm(os.path.join(root, "new", fn))
        rows.append({"clip": fn, "identical": pa == pb and da == db, "bytes": len(da)})
    print("audio identical", sum(r["identical"] for r in rows), "/", len(rows), flush=True)
    return {"clips": rows, "identical": sum(r["identical"] for r in rows), "total": len(rows), "validation_errors": errs}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--new", default=e5.NEW)
    ap.add_argument("--off", default="")
    ap.add_argument("--only", default="")
    ap.add_argument("--skip-render", action="store_true")
    a = ap.parse_args()
    res = {"base": "75af849 release, YR_ENABLE_AUDIO_GEN=ON", "new": "item 219 release, YR_ENABLE_AUDIO_GEN=ON"}
    res["audio"] = audio_compare(a.base, a.new)
    if not a.skip_render:
        only = set(filter(None, a.only.split(",")))
        exes = [("base", a.base), ("new", a.new), ("new_rerun", a.new)] + ([("off", a.off)] if a.off else [])
        out = []
        for key, (scene, cams) in e5.SCENES.items():
            if (only and key not in only) or not os.path.isfile(os.path.join(REPO, scene)):
                continue
            for tag, exe in exes:
                e5.capture(tag, exe, key)
            pairs = [("base vs new", "base", "new"), ("new vs new (rerun)", "new", "new_rerun")] + ([("base vs OFF build", "base", "off")] if a.off else [])
            for label, x, y in pairs:
                for cam in cams:
                    r = e5.diff(os.path.join(REPO, e5.OUT_REL, key, x, cam, "lit.png"), os.path.join(REPO, e5.OUT_REL, key, y, cam, "lit.png"))
                    out.append({"scene": scene, "pair": label, "camera": cam, **r})
                    print(key, label, cam, r, flush=True)
        res["render"] = {"capture": "1920x1080, render.capture_aov lit, 48 frames, fresh session per capture", "results": out}
    os.makedirs(os.path.join(F1, "results"), exist_ok=True)
    with open(os.path.join(F1, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)


if __name__ == "__main__":
    sys.exit(main())
