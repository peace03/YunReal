"""pack:tts-ko — offline Korean TTS (CosyVoice 3.0 or Qwen3-TTS). Not used at game time.

    python packs/tts_ko/tools/tts_ko.py --text "문을 열어 주세요." --out line.wav --align
    python packs/tts_ko/tools/tts_ko.py --model qwen3-custom --speaker sohee --text "..." --out line.wav
    python packs/tts_ko/tools/tts_ko.py --model qwen3-design --instruct "..." --text "..." --out line.wav
    python packs/tts_ko/tools/tts_ko.py --jobs jobs.json --report report.json   # one model load per model

The pack environment is built by `yunreal setup --packs tts-ko`; this script restarts itself inside
the right one. Reference audio for cloning must be synthetic or licensed for it; never use a real
person's voice without their consent.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
MODELS = {  # name -> (environment, weight folder)
    "cosyvoice3": ("cosyvoice3", "cosyvoice3"),
    "qwen3-base": ("qwen3", "qwen3_0.6b_base"),
    "qwen3-custom": ("qwen3", "qwen3_0.6b_customvoice"),
    "qwen3-design": ("qwen3", "qwen3_1.7b_voicedesign"),
}
DEFAULT_MODEL = "cosyvoice3"
SYSTEM = "You are a helpful assistant."


def pack_dir():
    root = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "models")
    return os.path.join(root, "tts-ko")


def env_python(env):
    base = os.path.join(pack_dir(), "env", env)
    return os.path.join(base, "Scripts", "python.exe") if os.name == "nt" else os.path.join(base, "bin", "python")


def finish(x, sr):
    """DC removal, silence trim, peak -3 dBFS, 5 ms fades (same intent as the engine's finishing)."""
    import numpy as np
    x = np.asarray(x, np.float32).reshape(-1)
    x = x - x.mean()
    loud = np.flatnonzero(np.abs(x) > 10 ** (-45 / 20))
    if loud.size:
        x = x[max(0, loud[0] - int(0.05 * sr)): loud[-1] + int(0.12 * sr)]
    peak = float(np.abs(x).max()) if x.size else 0.0
    if peak > 0:
        x = x * (10 ** (-3 / 20) / peak)
    n = min(int(0.005 * sr), x.size // 2)
    if n:
        ramp = np.linspace(0.0, 1.0, n, dtype=np.float32)
        x[:n] *= ramp
        x[-n:] *= ramp[::-1]
    return x


def check_instruction(instruct):
    """CosyVoice 3.0 reads Korean instructions aloud (17 of 20 lines in the A/B); English and Chinese
    ones leaked into none (docs/experiments/phase_g3c/LOG.md). Refuse Hangul instead of risking it."""
    import g2p_ko
    if any(g2p_ko.is_hangul(c) for c in instruct):
        raise ValueError("CosyVoice 3.0 speaks Korean instructions out loud: write --instruct in English "
                         "(e.g. 'Speak in a very angry tone.') or Chinese, or use --model qwen3-design")


class CosyVoice:
    def __init__(self):
        import torch
        src = os.path.join(pack_dir(), "src", "CosyVoice")
        matcha = os.path.join(src, "third_party", "Matcha-TTS")
        sys.path[:0] = [src, matcha]
        import compat
        compat.install("cosyvoice3")
        sys.modules["matcha.utils"].__path__ = [os.path.join(matcha, "matcha", "utils")]
        import types
        stub = types.ModuleType("cosyvoice.dataset.processor")  # training pipeline named by the yaml

        def _any(n):
            if n.startswith("__"):
                raise AttributeError(n)
            return lambda *a, **k: None

        stub.__getattr__ = _any
        import cosyvoice.dataset
        sys.modules["cosyvoice.dataset.processor"] = cosyvoice.dataset.processor = stub
        import cosyvoice.utils.file_utils as fu

        def load_wav(wav, target_sr, min_sr=16000):
            x, sr = compat.read_wav(wav)
            if sr != target_sr and sr < min_sr:
                raise ValueError(f"{wav}: sample rate {sr} below {min_sr}")
            return torch.from_numpy(compat.resample(x, sr, target_sr).copy())[None]

        fu.load_wav = load_wav
        from cosyvoice.cli.cosyvoice import CosyVoice3
        folder = os.path.join(pack_dir(), "cosyvoice3")
        self.m = CosyVoice3(folder, fp16=False)
        self.sr = self.m.sample_rate
        # Upstream clamps the vocoder output to +-0.99, which flat-tops loud lines; finish() sets the level.
        self.m.model.hift.audio_limit = 8.0

    def synth(self, job):
        import torch
        ref, text = job.get("ref"), job["text"]
        if not ref:
            raise ValueError("CosyVoice 3.0 has no built-in voice: pass --ref <wav> (synthetic or licensed)")
        if job.get("instruct"):
            check_instruction(job["instruct"])
            prompt = f"{SYSTEM} {job['instruct']}<|endofprompt|>"
            gen = self.m.inference_instruct2(text, prompt, ref, text_frontend=False)
        elif job.get("ref_text"):
            gen = self.m.inference_zero_shot(text, f"{SYSTEM}<|endofprompt|>{job['ref_text']}", ref, text_frontend=False)
        else:
            gen = self.m.inference_cross_lingual(f"{SYSTEM}<|endofprompt|>{text}", ref, text_frontend=False)
        return torch.cat([o["tts_speech"] for o in gen], dim=1).squeeze(0).cpu().numpy(), self.sr


class Qwen:
    def __init__(self, name):
        import torch
        import compat
        compat.install("qwen3")
        from qwen_tts import Qwen3TTSModel
        folder = os.path.join(pack_dir(), MODELS[name][1])
        self.name = name
        self.m = Qwen3TTSModel.from_pretrained(folder, device_map="cuda:0", dtype=torch.bfloat16,
                                               attn_implementation="sdpa")
        # A bfloat16 codec decoder quantizes the waveform (7-bit mantissa, audible as flat steps).
        self.m.model.speech_tokenizer.model.float()

    def synth(self, job):
        text = job["text"]
        kw = {"text": text, "language": "Korean", "max_new_tokens": int(12 * (0.45 * len(text) + 5))}
        if self.name == "qwen3-custom":
            # The 0.6B CustomVoice code drops `instruct` (qwen3_tts_model.py: tts_model_size "0b6").
            wavs, sr = self.m.generate_custom_voice(speaker=job.get("speaker", "sohee"),
                                                    instruct=job.get("instruct"), **kw)
        elif self.name == "qwen3-design":
            wavs, sr = self.m.generate_voice_design(instruct=job.get("instruct") or "", **kw)
        else:
            import compat
            if not job.get("ref"):
                raise ValueError("qwen3-base clones a reference: pass --ref <wav> (synthetic or licensed)")
            if job.get("instruct"):
                raise ValueError("qwen3-base (cloning) takes no instruction")
            wavs, sr = self.m.generate_voice_clone(ref_audio=compat.read_wav(job["ref"]), ref_text=job.get("ref_text"),
                                                   x_vector_only_mode=not job.get("ref_text"), **kw)
        return wavs[0], sr


def run_jobs(model, jobs, report):
    """All jobs of one model in one process (the report holds load time, per-line RTF and peak VRAM)."""
    import torch
    import compat
    t0 = time.perf_counter()
    engine = CosyVoice() if model == "cosyvoice3" else Qwen(model)
    torch.cuda.synchronize()
    rec = {"model": model, "load_s": round(time.perf_counter() - t0, 2),
           "vram_loaded_mib": torch.cuda.memory_reserved() >> 20, "lines": []}
    torch.cuda.reset_peak_memory_stats()
    for job in jobs:
        torch.manual_seed(int(job.get("seed", 1)))
        row = {k: job[k] for k in ("id", "text", "instruct", "ref", "speaker", "seed") if k in job}
        t0 = time.perf_counter()
        try:
            x, sr = engine.synth(job)
            torch.cuda.synchronize()
        except (ValueError, RuntimeError) as e:
            row["error"] = str(e)[:300]
            rec["lines"].append(row)
            print(f"[{model}] {job.get('id')}: {row['error']}", file=sys.stderr)
            continue
        dt = time.perf_counter() - t0
        raw_s = len(x) / sr
        x = finish(x, sr)
        compat.write_wav(job["out"], x, sr)
        row.update(out=job["out"], sample_rate=sr, audio_s=round(raw_s, 3), synth_s=round(dt, 3),
                   rtf=round(dt / max(raw_s, 1e-3), 3))
        rec["lines"].append(row)
        print(f"[{model}] {job.get('id', '')} {raw_s:.2f} s audio, RTF {row['rtf']}", flush=True)
    rec["vram_peak_reserved_mib"] = torch.cuda.max_memory_reserved() >> 20
    rec["vram_peak_allocated_mib"] = torch.cuda.max_memory_allocated() >> 20
    if report:
        with open(report, "w", encoding="utf-8") as f:
            json.dump(rec, f, ensure_ascii=False, indent=1)
    return rec


def main(argv=None):
    ap = argparse.ArgumentParser(description="offline Korean TTS (pack:tts-ko)")
    ap.add_argument("--model", choices=list(MODELS), default=DEFAULT_MODEL)
    ap.add_argument("--text")
    ap.add_argument("--out")
    ap.add_argument("--instruct", help="voice / emotion instruction (cosyvoice3: English or Chinese only; qwen3-design)")
    ap.add_argument("--ref", help="reference WAV to clone (synthetic or licensed only)")
    ap.add_argument("--ref-text", help="transcript of --ref")
    ap.add_argument("--speaker", help="qwen3-custom preset (default sohee)")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--align", action="store_true", help="also write subtitle / lipsync timestamps")
    ap.add_argument("--jobs", help="JSON list of jobs ({id,text,out,...}) for one --model")
    ap.add_argument("--report")
    a = ap.parse_args(argv)

    env = MODELS[a.model][0]
    python = env_python(env)
    if not os.path.exists(python):
        print(f"environment '{env}' is missing: run `yunreal setup --packs tts-ko"
              f"{' --with-optional' if env == 'qwen3' else ''}`", file=sys.stderr)
        return 2
    if os.path.normcase(sys.prefix) != os.path.normcase(os.path.dirname(os.path.dirname(python))):
        child = dict(os.environ, HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1", PYTHONUTF8="1")
        return subprocess.call([python, "-P", os.path.abspath(__file__), *(argv or sys.argv[1:])], env=child)

    sys.path.insert(0, HERE)
    if a.jobs:
        with open(a.jobs, encoding="utf-8") as f:
            jobs = json.load(f)
    else:
        if not a.text or not a.out:
            ap.error("--text and --out (or --jobs) are required")
        ref, ref_text = a.ref, a.ref_text
        if not ref and a.model == "cosyvoice3":
            ref = os.path.join(HERE, "..", "voices", "narrator_female.wav")  # synthetic (voices/README.md)
        if ref and not ref_text and os.path.exists(os.path.splitext(ref)[0] + ".txt"):
            with open(os.path.splitext(ref)[0] + ".txt", encoding="utf-8") as f:
                ref_text = f.read().strip()
        jobs = [{"id": "line", "text": a.text, "out": a.out, "instruct": a.instruct, "ref": ref,
                 "ref_text": ref_text, "seed": a.seed, **({"speaker": a.speaker} if a.speaker else {})}]
    rec = run_jobs(a.model, jobs, a.report)
    if any("error" in r for r in rec["lines"]):
        return 1
    if a.align:
        import align_ko
        align_ko.align_files([(j["out"], j["text"]) for j in jobs])
    return 0


if __name__ == "__main__":
    sys.exit(main())
