"""Alignment timing error without hand labels. usage (pack env python): g3c_align_check.py <wav dir> <job dir> <results dir>

Two synthesized lines are joined with exactly 1.0 s of digital silence. The sentence boundary is then
known from the signal itself: speech of A ends at its last 10 ms block above -35 dB of the peak, speech
of B starts at its first such block. The aligner gets the joined audio and both texts; the error of
"end of A's last word" and "start of B's first word" is reported.
"""
import json
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "..", "packs", "tts_ko", "tools"))
import compat  # noqa: E402

compat.install("qwen3")
import align_ko  # noqa: E402
import tts_ko  # noqa: E402

wav_dir, job_dir, res = sys.argv[1:4]
aligner = align_ko.Aligner(os.path.join(tts_ko.pack_dir(), "aligner_ko"))
rows = []
for model in ("cosyvoice3", "qwen3-base"):
    with open(os.path.join(job_dir, f"jobs_{model}.json"), encoding="utf-8") as f:
        jobs = [j for j in json.load(f) if j["kind"] == "neutral"]
    for a, b in zip(jobs, jobs[2:]):
        (xa, sr), (xb, _) = compat.read_wav(a["out"]), compat.read_wav(b["out"])

        def voiced(x):
            n = sr // 100
            floor = np.abs(x).max() * 10 ** (-35 / 20)
            on = [i for i in range(0, len(x) - n, n) if np.sqrt(np.mean(x[i:i + n] ** 2)) > floor]
            return on[0] / sr, (on[-1] + n) / sr

        joined = np.concatenate([xa, np.zeros(sr, np.float32), xb])
        al = align_ko.align(aligner, joined, sr, a["text"] + " " + b["text"])
        split = len(a["text"].split())
        end_a = al["words"][split - 1]["end"]
        start_b = al["words"][split]["start"]
        true_end, true_start = voiced(xa)[1], len(xa) / sr + 1.0 + voiced(xb)[0]
        rows.append({"a": a["id"], "b": b["id"], "end_error_s": round(end_a - true_end, 3),
                     "start_error_s": round(start_b - true_start, 3),
                     "min_word_score": min(w["score"] for w in al["words"]),
                     "low_score_words": [w["word"] for w in al["words"] if w["score"] < 0.2]})
summary = {"pairs": len(rows)}
for k in ("end_error_s", "start_error_s"):
    v = np.abs([r[k] for r in rows])
    summary[k] = {"median_abs": round(float(np.median(v)), 3), "p90_abs": round(float(np.percentile(v, 90)), 3),
                  "max_abs": round(float(v.max()), 3)}
with open(os.path.join(res, "align_check.json"), "w", encoding="utf-8") as f:
    json.dump({"summary": summary, "rows": rows}, f, ensure_ascii=False, indent=1)
print(json.dumps(summary))
