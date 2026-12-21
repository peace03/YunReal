# Item 217 (Phase E5 follow-up): local-only Stable Audio Open 1.0 SFX experiment, generation half.
# Runs in an isolated venv OUTSIDE the repository (torch + diffusers); the weights live outside the
# repository too and are never committed, bundled or redistributed. The engine does not import this.
#   <venv>\python -I e5_sao_generate.py --weights <local diffusers folder> --out <dir>
# --window full = the diffusers default: every request diffuses and decodes the whole 47.55 s window
# (transformer.config.sample_size = 1024 latents) and crops afterwards. --window fit shrinks that window to
# the requested length (latents rounded up to a multiple of 16; the DiT uses rotary positions, so the
# length is free), which is what makes short SFX cheap. The seconds_total conditioning is unchanged.
# Writes for every sample a raw float32 WAV (model output as-is, keeps samples beyond full scale) and a
# peak-normalised (-3 dBFS, gain only) float32 WAV, plus gen.json with timing and VRAM measures.
import argparse
import json
import os
import subprocess
import threading
import time

import numpy as np
import soundfile as sf
import torch
from diffusers import StableAudioPipeline

# The 15 procedural recipes of yr_audio_gen (11 synth + 4 procedural) with an English prompt each and a
# length close to the recipe's own render.
RECIPES = [
    ("laser", "retro sci-fi laser zap sound effect", 1.0),
    ("coin", "video game coin pickup sound effect, bright ding", 1.0),
    ("jump", "cartoon jump sound effect, quick rising pitch", 1.0),
    ("powerup", "video game power up sound effect, rising arpeggio", 1.5),
    ("explosion", "heavy explosion sound effect, deep boom", 3.0),
    ("hit", "punch hit sound effect, body impact thud", 1.0),
    ("click", "user interface button click sound effect", 1.0),
    ("beep", "short electronic beep sound effect", 1.0),
    ("alarm", "alarm siren sound effect", 2.0),
    ("whoosh", "fast whoosh swoosh sound effect", 1.0),
    ("chime", "bell chime ding sound effect", 1.5),
    ("footstep", "footsteps on concrete", 3.0),
    ("wind", "strong wind blowing ambience", 5.0),
    ("rain", "rain falling ambience", 5.0),
    ("impact", "metal crash impact sound effect", 2.0),
]
SEEDS = (11, 23)
NEGATIVE = "low quality, distorted, noise, music"
FULL_WINDOW = 1024  # transformer.config.sample_size of stable-audio-open-1.0 (47.55 s at 44.1 kHz, hop 2048)


class SmiPoll:
    """Samples GPU memory.used (MiB) with nvidia-smi every 100 ms; peak over the window."""

    def __init__(self):
        self.peak = 0
        self._stop = threading.Event()
        self._t = threading.Thread(target=self._run, daemon=True)

    @staticmethod
    def used():
        out = subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, check=True).stdout
        return int(out.strip().splitlines()[0])

    def _run(self):
        while not self._stop.is_set():
            self.peak = max(self.peak, self.used())
            time.sleep(0.1)

    def __enter__(self):
        self._t.start()
        return self

    def __exit__(self, *exc):
        self._stop.set()
        self._t.join()


def save(path, audio, rate):
    sf.write(path, audio.T.astype(np.float32), rate, subtype="FLOAT")


def run(pipe, prompt, seconds, seed, steps, window="full"):
    if window == "fit":
        hop = pipe.vae.hop_length
        n = -(-int(seconds * pipe.vae.config.sampling_rate) // hop)
        pipe.transformer.register_to_config(sample_size=max(16, -(-n // 16) * 16))
    else:
        pipe.transformer.register_to_config(sample_size=FULL_WINDOW)
    gen = torch.Generator("cuda").manual_seed(seed)
    torch.cuda.synchronize()
    t0 = time.perf_counter()
    out = pipe(prompt, negative_prompt=NEGATIVE, num_inference_steps=steps, audio_end_in_s=seconds,
               num_waveforms_per_prompt=1, generator=gen, guidance_scale=7.0).audios
    torch.cuda.synchronize()
    dt = time.perf_counter() - t0
    return out[0].float().cpu().numpy(), dt


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--weights", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--steps", type=int, default=100)  # model card default
    ap.add_argument("--window", choices=("full", "fit"), default="full")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    res = {"torch": torch.__version__, "cuda": torch.version.cuda, "gpu": torch.cuda.get_device_name(0),
           "steps": a.steps, "window": a.window, "guidance_scale": 7.0, "dtype": "float16", "negative_prompt": NEGATIVE}
    base = SmiPoll.used()
    res["smi_baseline_mib"] = base
    with SmiPoll() as poll:
        t0 = time.perf_counter()
        pipe = StableAudioPipeline.from_pretrained(a.weights, torch_dtype=torch.float16).to("cuda")
        pipe.set_progress_bar_config(disable=True)
        res["load_s"] = round(time.perf_counter() - t0, 2)
        res["weights_mib"] = round(torch.cuda.memory_allocated() / 2**20, 1)
        rate = pipe.vae.sampling_rate
        res["sample_rate"] = rate
        torch.cuda.reset_peak_memory_stats()
        # Warm-up (kernel selection, allocator) is excluded from the timings.
        run(pipe, "warm up click", 1.0, 1, a.steps, a.window)
        samples = []
        for i, (recipe, prompt, seconds) in enumerate(RECIPES):
            for seed in SEEDS:
                audio, dt = run(pipe, prompt, seconds, seed, a.steps, a.window)
                name = f"ml_{a.window}_{i:02d}_{recipe}_s{seed}"
                save(os.path.join(a.out, f"raw_{name}.wav"), audio, rate)
                peak = float(np.max(np.abs(audio))) if audio.size else 0.0
                norm = audio * (10 ** (-3 / 20) / peak) if peak > 1e-9 else audio
                save(os.path.join(a.out, f"norm_{name}.wav"), norm, rate)
                dur = audio.shape[-1] / rate
                samples.append({"name": name, "recipe": recipe, "prompt": prompt, "seed": seed, "seconds": round(dur, 3),
                                "gen_s": round(dt, 3), "audio_s_per_s": round(dur / dt, 4),
                                "raw_peak": round(peak, 4), "finite": bool(np.isfinite(audio).all())})
                print(json.dumps(samples[-1]), flush=True)
        res["torch_peak_allocated_mib"] = round(torch.cuda.max_memory_allocated() / 2**20, 1)
        res["torch_peak_reserved_mib"] = round(torch.cuda.max_memory_reserved() / 2**20, 1)
        # Step sweep: the same 10 s request at fewer steps (speed / quality trade, listening only).
        sweep = []
        for steps in (25, 50, 100):
            audio, dt = run(pipe, "rain falling ambience", 10.0, 5, steps, a.window)
            save(os.path.join(a.out, f"sweep_{a.window}_rain10s_{steps}steps.wav"), audio, rate)
            sweep.append({"steps": steps, "seconds": 10.0, "gen_s": round(dt, 3), "audio_s_per_s": round(10.0 / dt, 4)})
            print(json.dumps(sweep[-1]), flush=True)
        res["step_sweep_10s"] = sweep
    res["smi_peak_mib"] = poll.peak
    res["smi_peak_over_baseline_mib"] = poll.peak - base
    res["samples"] = samples
    tot_audio = sum(s["seconds"] for s in samples)
    tot_gen = sum(s["gen_s"] for s in samples)
    res["summary"] = {"n": len(samples), "audio_s": round(tot_audio, 2), "gen_s": round(tot_gen, 2),
                      "audio_s_per_s_total": round(tot_audio / tot_gen, 4),
                      "gen_s_p50": round(float(np.median([s["gen_s"] for s in samples])), 3),
                      "nonfinite": sum(not s["finite"] for s in samples)}
    with open(os.path.join(a.out, f"gen_{a.window}.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    print(json.dumps(res["summary"]))


if __name__ == "__main__":
    main()
