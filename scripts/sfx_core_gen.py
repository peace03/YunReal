#!/usr/bin/env python3
"""Offline core textures for hybrid SFX (Phase G3-b, tier 2): MOSS-SoundEffect v2.0 (Apache-2.0).

  python -P scripts/yunreal.py setup --packs pack:sfx-core          # weights (~11 GB), once
  <venv>/python -P scripts/sfx_core_gen.py --list
  <venv>/python -P scripts/sfx_core_gen.py --only explosion_core,debris_tail
  <venv>/python -P scripts/sfx_core_gen.py --prompt "a rusty iron gate slams shut" --seconds 3 --name gate --out ...
  python -P scripts/sfx_core_gen.py --self-test                     # trimming maths only, no model

Needs a Python with torch >= 2.6 (CUDA), transformers >= 4.51, safetensors and numpy; nothing else and no
code from the model repository. Offline only: the engine plays the resulting WAV files as layers of a
SoundCue ("cue:..."), next to synthesized transient / sub layers.

Fits in 8 GB: the text encoder runs on the CPU, the DiT alone sits on the GPU (bfloat16 linears, ~3 GB),
and it is freed before the VAE decodes just the seconds that are kept. The network below is a compact
re-implementation of the inference path of OpenMOSS/MOSS-TTS moss_soundeffect_v2 (Apache-2.0).
"""
from __future__ import annotations

import argparse
import gc
import hashlib
import json
import math
import os
import shutil
import sys
import time
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import yunreal  # noqa: E402

PACK = "sfx-core"
RATE = 48000
HOP = 960  # VAE samples per latent frame
FULL_SECONDS = 30  # the model always denoises a 30 s canvas and is told how much of it is sound

# name: (prompt, seconds kept, role in the cue, loop)
TEXTURES = {
    "explosion_core": ("A single huge close-range explosion blast, dense fiery body, no music, no voices", 4.0, "core"),
    "debris_tail": ("Rocks, dirt and debris raining down on the ground after an explosion", 5.0, "tail"),
    "gunshot_core": ("A single loud rifle gunshot outdoors with a short natural echo", 2.5, "core"),
    "metal_impact": ("A heavy steel plate is struck once by a sledgehammer, resonant metallic clang", 3.0, "core"),
    "wood_break": ("A thick wooden plank snaps and splinters", 2.5, "core"),
    "stone_crumble": ("A stone wall crumbles, large rocks tumbling and grinding", 4.0, "tail"),
    "glass_shatter": ("A large glass window shatters and shards fall on a tile floor", 3.0, "core"),
    "footstep_gravel": ("One single footstep of a heavy boot on gravel, close up", 1.5, "core"),
    "water_splash": ("A heavy object splashes into deep water", 3.0, "core"),
    "beast_growl": ("A huge monster growls slowly, deep guttural breathing creature", 4.0, "body"),
    "fire_crackle": ("A campfire crackling steadily, close up, no wind", 8.0, "body"),
    "door_creak": ("An old rusty metal door creaks open slowly in a large empty hall", 4.0, "body"),
}


# ---- signal clean-up (numpy only) -------------------------------------------------------------------

def finish(x, seconds: float, role: str):
    """Mono float array -> trimmed to the event, DC / rumble removed, faded, peak at -1 dBFS."""
    import numpy as np
    x = np.asarray(x, dtype=np.float64)
    spec = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1.0 / RATE)
    spec *= 1.0 / np.sqrt(1.0 + (25.0 / np.maximum(f, 1e-3)) ** 8)  # 25 Hz, zero phase
    x = np.fft.irfft(spec, len(x))
    hop = RATE // 200
    env = np.array([np.sqrt(np.mean(x[i:i + hop] ** 2)) for i in range(0, len(x) - hop, hop)])
    peak = env.max() if len(env) else 0.0
    if peak < 1e-4:
        raise ValueError("silent output")
    if role != "body":  # events: start 2 ms before the onset, so SoundCue layers line up
        first = int(np.argmax(env > peak * 0.1))
        x = x[max(0, first * hop - RATE // 500):]
        env = env[first:]
    alive = np.nonzero(env > peak * 0.0032)[0]  # -50 dB
    end = min(len(x), (int(alive[-1]) + 2) * hop + RATE // 20, int(seconds * RATE))
    x = x[:end].copy()
    fade_in, fade_out = RATE // 1000, min(len(x) // 4, RATE // 4 if end >= int(seconds * RATE) else RATE // 50)
    x[:fade_in] *= np.linspace(0.0, 1.0, fade_in)
    x[-fade_out:] *= np.cos(np.linspace(0.0, math.pi / 2, fade_out)) ** 2
    return (x * (10 ** (-1.0 / 20) / np.abs(x).max())).astype(np.float32)


def write_wav(path: str, x) -> None:
    import numpy as np
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    noise = np.random.default_rng(1).uniform(-0.5, 0.5, (2, len(x))).sum(0)  # TPDF dither
    data = np.clip(np.round(x * 32767.0 + noise), -32768, 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(data.tobytes())


def self_test() -> int:
    import numpy as np
    x = np.zeros(RATE * 4)
    t = np.arange(RATE) / RATE
    x[RATE:RATE * 2] = np.sin(2 * np.pi * 300 * t) * np.exp(-6 * t)
    y = finish(x + 0.05, 3.0, "core")
    onset = int(np.argmax(np.abs(y) > 0.1)) / RATE
    ok = onset < 0.012 and abs(np.abs(y).max() - 10 ** (-1 / 20)) < 1e-4 and abs(y.mean()) < 1e-2 and len(y) < RATE * 2 and abs(y[-1]) < 1e-6
    print("self-test", "ok" if ok else f"FAILED onset={onset} len={len(y)} mean={y.mean()}")
    return 0 if ok else 1


# ---- model ------------------------------------------------------------------------------------------

def build_modules():
    import torch
    from torch import nn
    import torch.nn.functional as F

    def rope(x, cos, sin):  # [b, heads, frames, head_dim]
        a, b = x.float().unflatten(-1, (-1, 2)).unbind(-1)
        return torch.stack((a * cos - b * sin, a * sin + b * cos), -1).flatten(-2)

    class Attention(nn.Module):
        def __init__(self, dim, heads):
            super().__init__()
            self.heads = heads
            self.q, self.k, self.v, self.o = (nn.Linear(dim, dim) for _ in range(4))
            self.norm_q, self.norm_k = nn.RMSNorm(dim, eps=1e-6), nn.RMSNorm(dim, eps=1e-6)

        def forward(self, x, ctx, pos=None):
            q, k, v = self.norm_q(self.q(x)), self.norm_k(self.k(ctx)), self.v(ctx)
            q, k, v = (t.unflatten(-1, (self.heads, -1)).transpose(1, 2) for t in (q, k, v))
            if pos is not None:
                q, k = rope(q, *pos), rope(k, *pos)
            y = F.scaled_dot_product_attention(q.to(v.dtype), k.to(v.dtype), v)
            return self.o(y.transpose(1, 2).flatten(-2))

    class Block(nn.Module):
        def __init__(self, dim, ffn, heads):
            super().__init__()
            self.self_attn, self.cross_attn = Attention(dim, heads), Attention(dim, heads)
            self.norm1 = nn.LayerNorm(dim, eps=1e-6, elementwise_affine=False)
            self.norm2 = nn.LayerNorm(dim, eps=1e-6, elementwise_affine=False)
            self.norm3 = nn.LayerNorm(dim, eps=1e-6)
            self.ffn = nn.Sequential(nn.Linear(dim, ffn), nn.GELU(approximate="tanh"), nn.Linear(ffn, dim))
            self.modulation = nn.Parameter(torch.zeros(1, 6, dim))

        def forward(self, x, ctx, t_mod, pos):
            s1, k1, g1, s2, k2, g2 = (self.modulation + t_mod).chunk(6, dim=1)
            h = self.norm1(x) * (1 + k1) + s1
            x = x + g1 * self.self_attn(h, h, pos)
            x = x + self.cross_attn(self.norm3(x), ctx)
            return x + g2 * self.ffn(self.norm2(x) * (1 + k2) + s2)

    class Head(nn.Module):
        def __init__(self, dim, out):
            super().__init__()
            self.norm = nn.LayerNorm(dim, eps=1e-6, elementwise_affine=False)
            self.head = nn.Linear(dim, out)
            self.modulation = nn.Parameter(torch.zeros(1, 2, dim))

    class Dit(nn.Module):
        def __init__(self, c):
            super().__init__()
            dim = c["dim"]
            self.freq_dim, self.dim, self.head_dim = c["freq_dim"], dim, dim // c["num_heads"]
            self.patch_embedding = nn.Conv1d(c["in_dim"], dim, 1)
            self.text_embedding = nn.Sequential(nn.Linear(c["text_dim"], dim), nn.GELU(approximate="tanh"), nn.Linear(dim, dim))
            self.time_embedding = nn.Sequential(nn.Linear(self.freq_dim, dim), nn.SiLU(), nn.Linear(dim, dim))
            self.time_projection = nn.Sequential(nn.SiLU(), nn.Linear(dim, dim * 6))
            self.blocks = nn.ModuleList(Block(dim, c["ffn_dim"], c["num_heads"]) for _ in range(c["num_layers"]))
            self.head = Head(dim, c["out_dim"])

        def forward(self, x, t, ctx):
            half = self.freq_dim // 2
            arg = t.double()[:, None] * torch.pow(10000.0, -torch.arange(half, device=t.device, dtype=torch.float64) / half)
            with torch.autocast(x.device.type, enabled=False):
                te = self.time_embedding(torch.cat((arg.cos(), arg.sin()), 1).float())
                t_mod = self.time_projection(te).unflatten(1, (6, self.dim))
            ctx = self.text_embedding(ctx)
            x = self.patch_embedding(x).transpose(1, 2)
            w = 1.0 / 10000.0 ** (torch.arange(0, self.head_dim, 2, device=x.device).double() / self.head_dim)
            a = torch.outer(torch.arange(x.shape[1], device=x.device).double(), w)
            pos = (a.cos().float(), a.sin().float())
            for b in self.blocks:
                x = b(x, ctx, t_mod, pos)
            shift, scale = (self.head.modulation + te[:, None]).chunk(2, dim=1)
            return self.head.head(self.head.norm(x) * (1 + scale) + shift).transpose(1, 2)

    class Snake(nn.Module):
        def __init__(self, ch):
            super().__init__()
            self.alpha = nn.Parameter(torch.ones(1, ch, 1))

        def forward(self, x):
            return x + torch.sin(self.alpha * x).pow(2) / (self.alpha + 1e-9)

    class Residual(nn.Module):
        def __init__(self, ch, d):
            super().__init__()
            self.block = nn.Sequential(Snake(ch), nn.Conv1d(ch, ch, 7, dilation=d, padding=3 * d), Snake(ch), nn.Conv1d(ch, ch, 1))

        def forward(self, x):
            return x + self.block(x)

    class Up(nn.Module):
        def __init__(self, a, b, s):
            super().__init__()
            self.block = nn.Sequential(Snake(a), nn.ConvTranspose1d(a, b, 2 * s, s, math.ceil(s / 2), output_padding=s % 2),
                                       Residual(b, 1), Residual(b, 3), Residual(b, 9))

        def forward(self, x):
            return self.block(x)

    class VaeDecoder(nn.Module):
        def __init__(self, latent, ch, rates):
            super().__init__()
            self.post_quant_conv = nn.Conv1d(latent, latent, 1)
            layers = [nn.Conv1d(latent, ch, 7, padding=3)]
            for i, s in enumerate(rates):
                layers.append(Up(ch >> i, ch >> (i + 1), s))
            last = ch >> len(rates)
            self.decoder = nn.Module()
            self.decoder.model = nn.Sequential(*layers, Snake(last), nn.Conv1d(last, 1, 7, padding=3), nn.Tanh())

        def forward(self, z):
            return self.decoder.model(self.post_quant_conv(z))

    return Dit, VaeDecoder


_BLOCK_KEYS = {"attn1.norm_": "self_attn.norm_", "attn2.norm_": "cross_attn.norm_", "attn1.to_out.0": "self_attn.o",
               "attn2.to_out.0": "cross_attn.o", "attn1.to_": "self_attn.", "attn2.to_": "cross_attn.",
               "ffn.net.0.proj": "ffn.0", "ffn.net.2": "ffn.2", "norm2.": "norm3.", "scale_shift_table": "modulation"}
_TOP_KEYS = {"condition_embedder.text_embedder.linear_": "text_embedding.", "condition_embedder.time_embedder.linear_": "time_embedding.",
             "condition_embedder.time_proj": "time_projection.1", "scale_shift_table": "head.modulation", "proj_out": "head.head"}


def rename_dit(key: str) -> str:
    if key.startswith("blocks."):
        _, i, rest = key.split(".", 2)
        for a, b in _BLOCK_KEYS.items():
            if rest.startswith(a):
                return f"blocks.{i}.{b}{rest[len(a):]}"
        return key
    for a, b in _TOP_KEYS.items():
        if key.startswith(a):
            rest = key[len(a):]
            if a.endswith("linear_"):  # linear_1 / linear_2 -> Sequential 0 / 2
                rest = {"1": "0", "2": "2"}[rest[0]] + rest[1:]
            return b + rest
    return key


class Generator:
    def __init__(self, model_dir: str, device: str = "cuda"):
        self.dir, self.device = model_dir, device
        self.dit = None
        self.peak = 0

    def encode(self, prompts: list[str]):
        """Last hidden states of Qwen3-1.7B, zero-padded to 512 tokens as in training. CPU."""
        import torch
        from transformers import AutoModel, AutoTokenizer
        tok = AutoTokenizer.from_pretrained(os.path.join(self.dir, "tokenizer"), local_files_only=True)
        enc = AutoModel.from_pretrained(os.path.join(self.dir, "text_encoder"), dtype=torch.bfloat16, local_files_only=True).eval()
        out = []
        with torch.no_grad():
            for p in prompts:
                emb = torch.zeros(1, 512, enc.config.hidden_size)
                ids = tok(" ".join(p.split()), return_tensors="pt", truncation=True, max_length=512).input_ids
                if ids.shape[1] > 0:  # the empty negative prompt stays all zero
                    emb[:, :ids.shape[1]] = enc(input_ids=ids, use_cache=False).last_hidden_state.float()
                out.append(emb)
        del enc
        gc.collect()
        return out

    def load_dit(self):
        import torch
        from safetensors import safe_open
        Dit, _ = build_modules()
        with open(os.path.join(self.dir, "transformer", "config.json"), encoding="utf-8") as f:
            cfg = json.load(f)
        with torch.device("meta"):
            dit = Dit(cfg)
        state = {}
        with safe_open(os.path.join(self.dir, "transformer", "diffusion_pytorch_model.safetensors"), "pt") as f:
            for key in f.keys():
                name = rename_dit(key)
                heavy = name.startswith("blocks.") and ("attn." in name or ".ffn." in name) and "norm" not in name
                state[name] = f.get_tensor(key).to(self.device, torch.bfloat16 if heavy else torch.float32)
        dit.load_state_dict(state, strict=True, assign=True)
        self.dit = dit.eval()

    def denoise(self, ctx, neg, seed: int, steps: int, cfg: float, shift: float):
        import torch
        x = torch.randn((1, 128, FULL_SECONDS * RATE // HOP), generator=torch.Generator("cpu").manual_seed(seed)).to(self.device)
        s = torch.linspace(1.0, 0.0, steps + 1)[:-1]
        s = shift * s / (1 + (shift - 1) * s)
        both = torch.cat((ctx, neg)).to(self.device)
        with torch.no_grad(), torch.autocast(self.device, dtype=torch.bfloat16):
            for i, sigma in enumerate(s):
                t = (sigma * 1000.0).to(self.device).repeat(2)
                pos, base = self.dit(x.repeat(2, 1, 1), t, both).float().chunk(2)
                nxt = s[i + 1] if i + 1 < steps else 0.0
                x = x + (base + cfg * (pos - base)) * float(nxt - sigma)
        return x.cpu()

    def decode(self, latents, seconds: list[float]):
        import torch
        self.dit = None
        gc.collect()
        torch.cuda.empty_cache()
        _, VaeDecoder = build_modules()
        # weights_only: the .pth is a plain dict of tensors plus the constructor arguments.
        blob = torch.load(os.path.join(self.dir, "vae", "vae_128d_48k.pth"), map_location="cpu", weights_only=True)
        k = blob["metadata"]["kwargs"]
        vae = VaeDecoder(k["latent_dim"], k["decoder_dim"], k["decoder_rates"])
        sd = {}
        for name, v in blob["state_dict"].items():
            if not name.startswith(("decoder.", "post_quant_conv.")):
                continue
            if name.endswith("weight_g"):
                continue
            if name.endswith("weight_v"):  # fold the weight normalisation in
                g = blob["state_dict"][name[:-1] + "g"]
                v, name = v * (g / v.flatten(1).norm(dim=1).view(-1, *[1] * (v.ndim - 1))), name[:-2]
            sd[name] = v
        vae.load_state_dict(sd, strict=True)
        vae.to(self.device).eval()
        out = []
        with torch.no_grad():
            for z, sec in zip(latents, seconds):
                n = min(z.shape[-1], int(sec * RATE / HOP) + 16)  # a little context past the cut
                out.append(vae(z[..., :n].to(self.device))[0, 0].float().cpu().numpy()[:int(sec * RATE)])
        return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default="", help="default: %%YR_SFX_CORE_DIR%% or %%LOCALAPPDATA%%\\YunReal\\sfx_core")
    ap.add_argument("--only", default="", help="comma-separated texture names (default: all)")
    ap.add_argument("--prompt", default="")
    ap.add_argument("--name", default="custom")
    ap.add_argument("--role", default="core", choices=("core", "tail", "body"))
    ap.add_argument("--seconds", type=float, default=4.0)
    ap.add_argument("--variants", type=int, default=1)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--steps", type=int, default=50)
    ap.add_argument("--cfg", type=float, default=4.0)
    ap.add_argument("--shift", type=float, default=5.0)
    ap.add_argument("--model-dir", default="", help="default: the pack in the model cache")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if a.list:
        for name, (prompt, sec, role) in TEXTURES.items():
            print(f"{name:16} {role:5} {sec:4.1f} s  {prompt}")
        return 0
    if not a.out:  # where the engine's "sfxcore:" clips look (yr_audio_gen core_texture_dir())
        a.out = os.environ.get("YR_SFX_CORE_DIR") or os.path.join(os.environ.get("LOCALAPPDATA", "."), "YunReal", "sfx_core")
    model = a.model_dir
    if not model:
        root = yunreal.model_cache_root()
        pack = yunreal.load_manifest()["packs"][PACK]
        if yunreal.status(PACK, pack, root)["installed"] is False:
            print("not installed; run: python -P scripts/yunreal.py setup --packs pack:sfx-core", file=sys.stderr)
            return 2
        model = os.path.join(root, pack["install_dir"])
    if a.prompt:
        jobs = {a.name: (a.prompt, a.seconds, a.role)}
    else:
        names = [n for n in a.only.split(",") if n] or list(TEXTURES)
        if bad := [n for n in names if n not in TEXTURES]:
            ap.error(f"unknown textures: {bad}")
        jobs = {n: TEXTURES[n] for n in names}
    if not all(0.5 <= j[1] <= FULL_SECONDS for j in jobs.values()) or a.steps < 4 or a.variants < 1:
        ap.error("seconds must be 0.5-30, steps >= 4, variants >= 1")

    os.environ.setdefault("TORCHDYNAMO_DISABLE", "1")
    import torch
    if not torch.cuda.is_available():
        print("needs a CUDA GPU", file=sys.stderr)
        return 2
    gen = Generator(model)
    cache = os.path.join(a.out, ".latents")
    os.makedirs(cache, exist_ok=True)
    t0 = time.perf_counter()
    ctx = gen.encode([f"{p} duration: {s:.1f}s" for p, s, _ in jobs.values()] + [""])
    t1 = time.perf_counter()
    gen.load_dit()
    torch.cuda.reset_peak_memory_stats()
    t2 = time.perf_counter()
    items, latents = [], []
    for (name, (prompt, sec, role)), c in zip(jobs.items(), ctx):
        for v in range(a.variants):
            t = time.perf_counter()
            # Finished latents are kept until the WAVs are written, so an interrupted batch resumes.
            key = hashlib.sha256(repr((prompt, sec, a.seed + v, a.steps, a.cfg, a.shift)).encode()).hexdigest()[:24]
            cached = os.path.join(cache, key + ".pt")
            if os.path.isfile(cached):
                latents.append(torch.load(cached, weights_only=True))
            else:
                latents.append(gen.denoise(c, ctx[-1], a.seed + v, a.steps, a.cfg, a.shift).cpu())
                torch.save(latents[-1], cached)
            items.append({"name": f"{name}_{v + 1}" if a.variants > 1 else name, "prompt": prompt, "seconds": sec, "role": role,
                          "seed": a.seed + v, "steps": a.steps, "cfg": a.cfg, "denoise_s": round(time.perf_counter() - t, 2)})
            print(items[-1]["name"], items[-1]["denoise_s"], "s", flush=True)
    dit_peak = torch.cuda.max_memory_allocated()
    t3 = time.perf_counter()
    gen.dit = None
    gc.collect()
    torch.cuda.empty_cache()
    torch.cuda.reset_peak_memory_stats()
    pcm = gen.decode(latents, [i["seconds"] for i in items])
    vae_peak = torch.cuda.max_memory_allocated()
    failed = 0
    for item, x in zip(items, pcm):
        path = os.path.join(a.out, item["name"] + ".wav")
        try:
            y = finish(x, item["seconds"], item["role"])
        except ValueError as e:
            item["error"] = str(e)
            failed += 1
            continue
        write_wav(path, y)
        with open(path, "rb") as f:
            item["sha256"] = hashlib.sha256(f.read()).hexdigest()
        item["kept_s"] = round(len(y) / RATE, 3)
    report = {"model": "OpenMOSS-Team/MOSS-SoundEffect-v2.0", "license": "Apache-2.0", "items": items,
              "encode_s": round(t1 - t0, 1), "load_dit_s": round(t2 - t1, 1), "denoise_s": round(t3 - t2, 1),
              "decode_s": round(time.perf_counter() - t3, 1), "dit_peak_mib": dit_peak >> 20, "vae_peak_mib": vae_peak >> 20}
    manifest = os.path.join(a.out, "sfx_core_manifest.json")
    if os.path.isfile(manifest):  # keep the entries of earlier runs
        with open(manifest, encoding="utf-8") as f:
            made = {i["name"] for i in items}
            report["items"] = [i for i in json.load(f)["items"] if i["name"] not in made] + items
    with open(manifest, "w", encoding="utf-8") as f:
        json.dump(report, f, indent=1)
    if not failed:
        shutil.rmtree(cache, ignore_errors=True)
    print(json.dumps({k: v for k, v in report.items() if k != "items"}))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
