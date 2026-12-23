"""Does the emotion instruction change the delivery? usage: g3c_prosody.py <job dir> <results dir>

Per emotion and model: median F0 (autocorrelation on voiced 40 ms frames), F0 spread, speaking time and
level relative to peak (files are peak-normalised, so absolute loudness is not comparable). This shows
that something changed, not that it sounds like the emotion: that needs ears.
"""
import collections
import glob
import json
import os
import sys
import wave

import numpy as np

job_dir, res = sys.argv[1:3]


def features(path):
    with wave.open(path) as w:
        sr = w.getframerate()
        x = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(np.float32) / 32768
    n, hop, lo, hi = int(0.04 * sr), int(0.01 * sr), sr // 450, sr // 70
    f0, loud = [], []
    for a in range(0, len(x) - n, hop):
        s = x[a:a + n] - x[a:a + n].mean()
        rms = np.sqrt(np.mean(s * s))
        if rms < 0.02:
            continue
        loud.append(rms)
        r = np.fft.irfft(np.abs(np.fft.rfft(s, 2 * n)) ** 2)[:n]
        k = lo + int(np.argmax(r[lo:hi]))
        if r[k] > 0.45 * r[0]:
            f0.append(sr / k)
    f0 = np.array(f0)
    return {"f0_hz": float(np.median(f0)), "f0_spread_st": float(np.std(12 * np.log2(f0 / np.median(f0)))),
            "dur_s": len(x) / sr, "rms_db": float(20 * np.log10(np.mean(loud)))}


rows = collections.defaultdict(list)
for job_file in glob.glob(os.path.join(job_dir, "jobs_*.json")):
    model = os.path.basename(job_file)[5:-5]
    if model not in ("cosyvoice3", "qwen3-design"):
        continue
    with open(job_file, encoding="utf-8") as f:
        for j in json.load(f):
            if not os.path.exists(j["out"]):
                continue
            if j["kind"] == "neutral" and "_f_" in j["id"]:
                rows[(model, "neutral", "-")].append(features(j["out"]))
            elif j["kind"] == "emotion":
                emo, lang = j["id"].split("_")[2].split("-")
                if not (model == "cosyvoice3" and lang == "ko"):  # those read the instruction aloud
                    rows[(model, emo, lang)].append(features(j["out"]))
out = [{"model": m, "emotion": e, "lang": lang, "n": len(v), **{k: round(float(np.mean([r[k] for r in v])), 2) for k in v[0]}}
       for (m, e, lang), v in sorted(rows.items())]
with open(os.path.join(res, "prosody.json"), "w", encoding="utf-8") as f:
    json.dump(out, f, indent=1)
for r in out:
    print(r)
