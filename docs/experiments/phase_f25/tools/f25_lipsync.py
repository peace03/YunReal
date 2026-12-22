"""Item 225: lipsync comparison of three offline bakes on the same lines and face shapes —
A2F-3D v2.3 (Mark), A2F-3D v3.0 (Mark, 2-step diffusion) and the phoneme -> viseme fallback.

    python -P docs/experiments/phase_f25/tools/f25_lipsync.py --shapes <YR_F2A_DUMP_SHAPES file> --bake-python <venv python>

Timed bakes (DirectML, VRAM) run one after another; the quality-only runs (other seed, Audio2Emotion
input) run side by side. Clips / npy land in docs/experiments/phase_f25/out/lipsync (ignored by Git), the
summary in results/lipsync.json. No ground truth exists: r is agreement between bakes, bilabial
closure (lip gap under 2 mm in /p b m/) is the only absolute score.
"""

import argparse
import json
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
EXP = os.path.join(HERE, "..", "..")
sys.path[:0] = [os.path.join(EXP, "phase_d1a", "tools"), os.path.join(EXP, "phase_f2a", "tools")]
from mcp_session import REPO, Session  # noqa: E402
from compare_lipsync import ARKIT, MOUTH, energy_db, gap_basis, load_shapes, pearson, sample_clip  # noqa: E402
from f2a_lipsync import LINES  # noqa: E402

F25 = os.path.join(REPO, "docs", "experiments", "phase_f25")
OUT = os.path.join(F25, "out", "lipsync")
A2F = os.path.join(REPO, "packs", "lipsync", "tools", "a2f_bake.py")
GAP0_MM = 0.45


def p(name):
    return os.path.join(OUT, name)


def bake_cmd(py, ln, tag, model, extra=(), emotion=True, provider="dml"):
    cmd = [py, "-P", A2F, "--wav", p(ln["id"] + ".wav"), "--out", p(f"{ln['id']}.{tag}.yfacial.json"), "--model", model,
           "--provider", provider, "--frames-npy", p(f"{ln['id']}.{tag}.npy"), "--report", p(f"{ln['id']}.{tag}.report.json"), *extra]
    for e in ln["a2f"] if emotion else []:
        cmd += ["--emotion", e]
    return cmd


def closure(gap, spans, fps):
    """Share of /p b m/ with the lips closed at the span centre, and anywhere in the span (+-1 frame)."""
    centre, anywhere = [], []
    for s in spans:
        if s["viseme"] != "PP":
            continue
        n = len(gap) - 1
        centre.append(gap[min(n, round(0.5 * (s["start_s"] + s["end_s"]) * fps))] < 2.0)
        a, b = int(s["start_s"] * fps) - 1, int(np.ceil(s["end_s"] * fps)) + 1
        anywhere.append(gap[max(0, a):min(n, b) + 1].min() < 2.0)
    return {"count": len(centre), "centre": round(float(np.mean(centre)), 3), "in_span": round(float(np.mean(anywhere)), 3)}


def pair(ga, gb, wa, wb, voiced):
    lags = range(-6, 7)
    xc = [pearson(ga[max(0, l):len(ga) + min(0, l)], gb[max(0, -l):len(gb) - max(0, l)]) for l in lags]
    ma, mb = wa[:, MOUTH], wb[:, MOUTH]
    cos = (ma * mb).sum(1) / (np.linalg.norm(ma, axis=1) * np.linalg.norm(mb, axis=1) + 1e-9)
    j = ARKIT.index("jawOpen")
    return {"gap_r": round(pearson(ga, gb), 3), "gap_mae_mm": round(float(np.abs(ga - gb).mean()), 2),
            "best_lag_frames": int(lags[int(np.argmax(xc))]), "best_lag_r": round(max(xc), 3),
            "jaw_r": round(pearson(wa[:, j], wb[:, j]), 3), "mouth_cosine_voiced": round(float(cos[voiced].mean()), 3)}


def analyse(ln, basis, fps=30.0):
    spans = json.load(open(p(ln["id"] + ".spans.json"), encoding="utf-8"))
    w = {t: np.load(p(f"{ln['id']}.{t}.npy")) for t in ("v23", "v30", "v23_raw", "v30_raw", "v30_seed1", "v30_auto") if os.path.isfile(p(f"{ln['id']}.{t}.npy"))}
    n = min(len(x) for x in w.values())
    w = {k: x[:n] for k, x in w.items()}
    w["fallback"] = sample_clip(json.load(open(p(ln["id"] + ".fallback.yfacial.json"), encoding="utf-8")), fps, n)
    voiced = energy_db(p(ln["id"] + ".wav"), fps, n) > -35.0
    gap = {k: GAP0_MM + x @ basis * 1000.0 for k, x in w.items()}
    # Opening the network itself put on NVIDIA's face, as a gap of our mesh (its jawOpen = 1 gap).
    src = {k: np.array(ln[k]["lips"]["opening"][:n]) * basis[ARKIT.index("jawOpen")] * 1000.0 for k in ("v23", "v30")}
    pairs = [("v30", "v23"), ("fallback", "v23"), ("fallback", "v30"), ("v30_seed1", "v30"), ("v30_auto", "v30")]
    return {"frames": n,
            "gap_mean_mm": {k: round(float(g.mean()), 2) for k, g in gap.items()},
            "gap_min_mm": {k: round(float(g.min()), 2) for k, g in gap.items()},
            "source": {k: {"gap_r": round(pearson(gap[k], g), 3), "gap_r_raw_mouth_close": round(pearson(gap[k + "_raw"], g), 3),
                           "gap_mae_mm": round(float(np.abs(gap[k] - g).mean()), 2), "bilabial": closure(g, spans, fps)}
                       for k, g in src.items()},
            "gap_max_mm": {k: round(float(g.max()), 2) for k, g in gap.items()},
            "bilabial": {k: closure(g, spans, fps) for k, g in gap.items()},
            "pairs": {f"{a}_vs_{b}": pair(gap[b], gap[a], w[b], w[a], voiced) for a, b in pairs if a in gap},
            "gap_curves_mm": {k: [round(float(x), 2) for x in g] for k, g in gap.items()}}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--shapes", required=True)
    ap.add_argument("--bake-python", default=sys.executable)
    ap.add_argument("--exe")
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    out = {"tts_cache": [], "lines": []}
    s = Session("samples/skyline42/skyline42_f2a_face.yun.scene.json", width=640, height=360, log=os.path.join(F25, "out", "lipsync.log"),
                **({"exe": args.exe} if args.exe else {}))
    try:
        for ln in LINES:
            wav = p(ln["id"] + ".wav")
            fresh = s.call("audio.tts", text=ln["text"], voice=ln["voice"], use_cache=False)
            miss = s.call("audio.tts", text=ln["text"], voice=ln["voice"])  # stores (or repairs an old entry)
            hit = s.call("audio.tts", text=ln["text"], voice=ln["voice"], output_path=wav)
            out["tts_cache"].append({"id": ln["id"], "phonemes": fresh["phonemes"], "hit": hit["cache_hit"], "spans": len(hit["spans"]),
                                     "phonemes_equal": fresh["phonemes"] == miss["phonemes"] == hit["phonemes"] != "", "spans_equal": miss["spans"] == hit["spans"],
                                     "fresh_infer_ms": fresh["infer_ms"], "hit_infer_ms": hit["infer_ms"], "first_call_realigned": miss["realigned"], "realigned": hit["realigned"]})
            print(out["tts_cache"][-1], flush=True)
            fb = s.call("facial.bake_lipsync", wav=wav, phonemes=hit["phonemes"], output_path=p(ln["id"] + ".fallback.yfacial.json"),
                        emotion=ln["emotion"], emotion_strength=0.6 if ln["emotion"] != "neutral" else 0.0)
            json.dump(fb["spans"], open(p(ln["id"] + ".spans.json"), "w", encoding="utf-8"))
            ln["fallback"] = {"ms_per_audio_s": (fb["align_ms"] + fb["bake_ms"]) / max(1e-6, fb["duration_s"]), "keys": fb["keys"], "vram_delta_mb": 0}
    finally:
        s.close()
    py = args.bake_python
    # The first DirectML run compiles shaders for the driver cache; it is not part of the comparison.
    subprocess.run(bake_cmd(py, LINES[0], "v23", "v2.3"), check=True, cwd=REPO, capture_output=True)
    subprocess.run(bake_cmd(py, LINES[0], "v30", "v3.0"), check=True, cwd=REPO, capture_output=True)
    for ln in LINES:
        for tag, model in [("v23", "v2.3"), ("v30", "v3.0")]:
            subprocess.run(bake_cmd(py, ln, tag, model), check=True, cwd=REPO, capture_output=True)
            ln[tag] = json.load(open(p(f"{ln['id']}.{tag}.report.json"), encoding="utf-8"))
    for extra in [("v23_raw", ["--raw-mouth-close"], True), ("v30_raw", ["--raw-mouth-close"], True),
                  ("v30_seed1", ["--seed", "1"], True), ("v30_auto", ["--emotion-auto"], False)]:
        model = "v2.3" if extra[0].startswith("v23") else "v3.0"
        jobs = [subprocess.Popen(bake_cmd(py, ln, extra[0], model, extra[1], extra[2]), cwd=REPO, stdout=subprocess.DEVNULL) for ln in LINES]
        if any([j.wait() for j in jobs]):
            sys.exit(f"{extra[0]} bake failed")
        for ln in LINES:
            ln[extra[0]] = json.load(open(p(f"{ln['id']}.{extra[0]}.report.json"), encoding="utf-8"))
    basis = gap_basis(*load_shapes(args.shapes))
    for ln in LINES:
        ln["compare"] = analyse(ln, basis)
        print(ln["id"], json.dumps({k: v for k, v in ln["compare"].items() if k != "gap_curves_mm"}), flush=True)
        out["lines"].append(ln)
    os.makedirs(os.path.join(F25, "results"), exist_ok=True)
    with open(os.path.join(F25, "results", "lipsync.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, indent=1, ensure_ascii=False)


if __name__ == "__main__":
    main()
