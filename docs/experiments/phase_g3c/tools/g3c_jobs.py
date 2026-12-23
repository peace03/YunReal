"""Build the A/B job files (one per model). usage: g3c_jobs.py <wav out dir> <job dir>"""
import json
import os
import sys
import zlib

from g3c_jobs_data import DESIGN, EMOTION_LINES, EMOTIONS, LINES, REF_TEXT

out, job_dir = sys.argv[1], sys.argv[2]
refs = {"f": f"{out}/g3c_ref_female_s2.wav", "m": f"{out}/g3c_ref_male_s1.wav"}


def job(model, kind, key, line, **kw):
    ident = f"{model}_{kind}_{key}_l{line + 1}"
    return {"id": ident, "kind": kind, "text": LINES[line], "out": f"{out}/g3c_{ident}.wav",
            "seed": zlib.crc32(f"{key}{line}".encode()) % 10000, **kw}


jobs = {m: [] for m in ("cosyvoice3", "qwen3-base", "qwen3-custom", "qwen3-design")}
for i in range(len(LINES)):
    for k, ref in refs.items():
        for m in ("cosyvoice3", "qwen3-base"):
            jobs[m].append(job(m, "neutral", k, i, ref=ref, ref_text=REF_TEXT))
    jobs["qwen3-custom"].append(job("qwen3-custom", "neutral", "f", i, speaker="sohee"))
    jobs["qwen3-design"].append(job("qwen3-design", "neutral", "f", i, instruct=DESIGN))
for emo, texts in EMOTIONS.items():
    for lang, instruct in zip(("ko", "en", "zh"), texts):
        for i in EMOTION_LINES:
            key = f"{emo}-{lang}"
            jobs["cosyvoice3"].append(job("cosyvoice3", "emotion", key, i, ref=refs["f"], instruct=instruct))
            jobs["qwen3-design"].append(job("qwen3-design", "emotion", key, i, instruct=f"{DESIGN} {instruct}"))
            jobs["qwen3-custom"].append(job("qwen3-custom", "emotion", key, i, speaker="sohee", instruct=instruct))
for m, j in jobs.items():
    with open(os.path.join(job_dir, f"jobs_{m}.json"), "w", encoding="utf-8") as f:
        json.dump(j, f, ensure_ascii=False, indent=1)
    print(m, len(j))
