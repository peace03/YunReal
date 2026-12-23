"""RTF / VRAM per model on one fixed set, plus two checks. usage: g3c_bench.py <wav dir> <job dir> <results dir>

VRAM: torch peak of the synthesis process, and the device-wide nvidia-smi peak above the idle level
(includes the CUDA context). CPU load is sampled because the autoregressive loop is CPU bound.
"""
import hashlib
import json
import os
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "..", "..", "packs", "tts_ko", "tools", "tts_ko.py")
sys.path.insert(0, HERE)
out, job_dir, res = sys.argv[1:4]


def smi():
    r = subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"], capture_output=True, text=True)
    return int(r.stdout.split()[0])


def cpu_load():
    r = subprocess.run(["powershell", "-NoProfile", "-Command", "(Get-CimInstance Win32_Processor).LoadPercentage"],
                       capture_output=True, text=True)
    return int(r.stdout.split()[0])


def run(model, jobs):
    path, report = os.path.join(job_dir, f"bench_{model}.json"), os.path.join(job_dir, f"bench_rep_{model}.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(jobs, f, ensure_ascii=False)
    idle, peak, cpu, stop = smi(), [0], [], threading.Event()

    def sample():
        while not stop.is_set():
            peak[0] = max(peak[0], smi())
            cpu.append(cpu_load())
            time.sleep(1.0)

    t = threading.Thread(target=sample)
    t.start()
    t0 = time.perf_counter()
    subprocess.run([sys.executable, "-P", TOOL, "--model", model, "--jobs", path, "--report", report], check=True)
    wall = time.perf_counter() - t0
    stop.set()
    t.join()
    with open(report, encoding="utf-8") as f:
        rec = json.load(f)
    lines = [r for r in rec["lines"] if "rtf" in r]
    warm = lines[1:]  # the first line pays one-off kernel set-up
    return {"model": model, "load_s": rec["load_s"], "wall_s": round(wall, 1), "idle_mib": idle,
            "device_delta_peak_mib": peak[0] - idle, "torch_peak_reserved_mib": rec["vram_peak_reserved_mib"],
            "torch_peak_allocated_mib": rec["vram_peak_allocated_mib"], "first_line_rtf": lines[0]["rtf"],
            "rtf_warm": round(sum(r["synth_s"] for r in warm) / sum(r["audio_s"] for r in warm), 3),
            "cpu_load_median_pct": sorted(cpu)[len(cpu) // 2]}, rec


import g3c_jobs_data as d  # noqa: E402

refs = {"ref": f"{out}/g3c_ref_female_s2.wav", "ref_text": d.REF_TEXT}
extra = {"cosyvoice3": refs, "qwen3-base": refs, "qwen3-custom": {"speaker": "sohee"}, "qwen3-design": {"instruct": d.DESIGN}}
rows = []
for model, kw in extra.items():
    jobs = [{"id": f"bench{i}", "text": d.LINES[i], "out": f"{job_dir}/bench_{model}_{i}.wav", "seed": i + 1, **kw} for i in range(6)]
    rows.append(run(model, jobs)[0])
    print(json.dumps(rows[-1]), flush=True)
    with open(os.path.join(res, "bench.json"), "w", encoding="utf-8") as f:
        json.dump(rows, f, indent=1)

# qwen3-custom 0.6B: same seed with and without an instruction
jobs = [{"id": k, "text": d.LINES[0], "out": f"{job_dir}/ignore_{k}.wav", "seed": 7, "speaker": "sohee", **kw}
        for k, kw in (("plain", {}), ("angry", {"instruct": "Speak in a very angry tone."}))]
run("qwen3-custom", jobs)
digest = [hashlib.sha256(open(j["out"], "rb").read()).hexdigest() for j in jobs]
with open(os.path.join(res, "custom_instruct_ignored.json"), "w", encoding="utf-8") as f:
    json.dump({"same_wav": digest[0] == digest[1], "sha256": digest}, f, indent=1)
print("custom instruct ignored:", digest[0] == digest[1], flush=True)

# more English / Chinese instruction lines for CosyVoice (other sentences than the A/B set)
jobs = []
for emo, texts in d.EMOTIONS.items():
    for lang, instruct in zip(("en", "zh"), texts[1:]):
        for i in (2, 3, 5, 7):
            ident = f"cosyvoice3_emotion2_{emo}-{lang}_l{i + 1}"
            jobs.append({"id": ident, "kind": "emotion2", "text": d.LINES[i], "out": f"{out}/g3c_{ident}.wav",
                         "seed": 100 + len(jobs), "instruct": instruct, "ref": refs["ref"]})
subprocess.run([sys.executable, "-P", TOOL, "--model", "cosyvoice3", "--jobs",
                (lambda p: (json.dump(jobs, open(p, "w", encoding="utf-8"), ensure_ascii=False), p)[1])(
                    os.path.join(job_dir, "jobs_cosyvoice3-more.json"))], check=True)
