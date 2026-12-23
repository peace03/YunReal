"""ASR round trip + forced-alignment checks over the A/B WAVs (evaluation only, not part of the pack).

    <pack env python> g3c_eval.py <job dir> <whisper dir> <results dir>

Instruction leakage: the ASR transcript (openai/whisper-large-v3-turbo, MIT) is compared with the text
that should be spoken. A line is flagged when the transcript carries words of the instruction, foreign
script, or is clearly longer than the text; extra voiced time before / after the aligned text is
measured separately, so speech the ASR drops is still seen.
"""
import glob
import json
import os
import re
import sys

import numpy as np
import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "..", "packs", "tts_ko", "tools"))
import compat  # noqa: E402

compat.install("qwen3")
import align_ko  # noqa: E402
import g2p_ko  # noqa: E402
import tts_ko  # noqa: E402
from transformers import WhisperForConditionalGeneration, WhisperProcessor  # noqa: E402

job_dir, asr_dir, out_dir = sys.argv[1:4]
proc = WhisperProcessor.from_pretrained(asr_dir)
asr = WhisperForConditionalGeneration.from_pretrained(asr_dir, dtype=torch.float16).to("cuda").eval()
aligner = align_ko.Aligner(os.path.join(tts_ko.pack_dir(), "aligner_ko"))


def transcribe(x16k):
    """Language is left to Whisper so leaked English / Chinese is written as such."""
    feats = proc(x16k, sampling_rate=16000, return_tensors="pt").input_features.to("cuda", torch.float16)
    ids = asr.generate(feats, task="transcribe", max_new_tokens=200)
    return proc.batch_decode(ids, skip_special_tokens=True)[0].strip()


def norm(s):
    return "".join(c for c in g2p_ko.read_numbers(s).lower() if c.isalnum())


def cer(ref, hyp):
    d = list(range(len(hyp) + 1))
    for i, a in enumerate(ref, 1):
        prev, d[0] = d[0], i
        for j, b in enumerate(hyp, 1):
            prev, d[j] = d[j], min(d[j] + 1, d[j - 1] + 1, prev + (a != b))
    return d[-1] / max(1, len(ref))


INSTRUCTION_KO = ("목소리", "말해", "속삭", "화난", "슬프", "기쁘", "들뜬", "겁에", "질려")
rows = []
for job_file in sorted(glob.glob(os.path.join(job_dir, "jobs_*.json"))):
    model = os.path.basename(job_file)[5:-5]
    with open(job_file, encoding="utf-8") as f:
        jobs = json.load(f)
    for j in jobs:
        if not os.path.exists(j["out"]):
            continue
        x, sr = compat.read_wav(j["out"])
        hyp = transcribe(compat.resample(x, sr, 16000))
        ref_n, hyp_n = norm(j["text"]), norm(hyp)
        foreign = re.findall(r"[A-Za-z一-鿿]{2,}", hyp)
        words = [w for w in INSTRUCTION_KO if w in hyp and w not in j["text"]]
        row = {"id": j["id"], "model": model, "kind": j["kind"], "text": j["text"], "asr": hyp,
               "cer": round(cer(ref_n, hyp_n), 3), "length_ratio": round(len(hyp_n) / len(ref_n), 3),
               "foreign": foreign, "instruction_words": words, "audio_s": round(len(x) / sr, 3)}
        row["leak"] = bool(foreign or words or row["length_ratio"] > 1.3)
        try:
            al = align_ko.align(aligner, x, sr, j["text"])
            first, last = al["words"][0]["start"], al["words"][-1]["end"]
            row["voiced_before_s"] = round(first, 3)
            row["voiced_after_s"] = round(len(x) / sr - last, 3)
            row["align_score"] = round(float(np.mean([w["score"] for w in al["words"]])), 3)
        except ValueError as e:
            row["align_error"] = str(e)
        rows.append(row)
        print(row["id"], row["cer"], "LEAK" if row["leak"] else "", flush=True)

with open(os.path.join(out_dir, "asr_eval.json"), "w", encoding="utf-8") as f:
    json.dump(rows, f, ensure_ascii=False, indent=1)
summary = {}
for r in rows:
    s = summary.setdefault(f"{r['model']}/{r['kind']}", {"n": 0, "cer": [], "leaks": 0, "bad_cer": 0, "long_tail": 0})
    s["n"] += 1
    s["cer"].append(r["cer"])
    s["leaks"] += r["leak"]
    s["bad_cer"] += r["cer"] > 0.2
    s["long_tail"] += max(r.get("voiced_before_s", 0), r.get("voiced_after_s", 0)) > 0.8
for s in summary.values():
    s["cer_mean"] = round(float(np.mean(s["cer"])), 4)
    s["cer_median"] = round(float(np.median(s["cer"])), 4)
    del s["cer"]
with open(os.path.join(out_dir, "asr_summary.json"), "w", encoding="utf-8") as f:
    json.dump(summary, f, indent=1)
print(json.dumps(summary, indent=1))
