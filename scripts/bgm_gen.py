#!/usr/bin/env python3
"""Offline BGM loop generator (item 230, Phase F3-B): ACE-Step 1.5 turbo through acestep.cpp.

  python -P scripts/yunreal.py setup --packs pack:bgm      # weights (~3.7 GB), once
  python -P scripts/bgm_gen.py --build                     # pinned runtime, once (VS + Vulkan SDK + git)
  python -P scripts/bgm_gen.py --prompt "calm forest exploration, soft strings" --bpm 90 --seconds 30 --out loop.wav
  python -P scripts/bgm_gen.py --self-test                 # loop / level maths only, no GPU

  ... --quality hq      # XL SFT 4B DiT, 50 steps + CFG (setup --packs pack:bgm --with-optional)
  ... --master          # light mastering: 30 Hz high-pass, +2 dB air shelf, L/R balance, -16 LUFS, -1 dBTP
  ... --source old.wav  # re-render an existing track's timbre, keeping its melody (cover-nofsq)

Offline only: nothing here runs inside the engine frame and no language model is loaded (ACE-Step's LM
planner is not part of the pack; the DiT is driven by the caption directly). The runtime is built next to
the weights (<model cache>/ace-step-1.5/runtime), so `setup --clean-cache bgm` removes both.
Call shape follows the create -> request -> result-code -> close pattern of NVIDIA/game-agent-sdk
(Apache-2.0); no code from it is used. Stereo 48 kHz 16-bit WAV out.
"""
from __future__ import annotations

import argparse
import array
import collections
import dataclasses
import json
import math
import operator
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import yunreal  # noqa: E402

PACK = "bgm"
RATE_HOP_S = 0.01  # envelope hop for the loop-point search


TURBO_DIT = "acestep-v15-turbo-Q8_0.gguf"
# Item 232. Turbo ignores guidance (distilled), so CFG only applies to the SFT preset.
PRESETS = {"turbo": {}, "hq": {"dit": "acestep-v15-xl-sft-Q8_0.gguf", "steps": 50, "guidance": 7.0, "shift": 3.0,
                             "lead_s": 4.0, "tail_s": 10.0}}  # SFT writes a longer fade-in and outro


@dataclasses.dataclass
class BgmConfig:
    cache_root: str = ""  # default: yunreal.model_cache_root()
    dit: str = TURBO_DIT
    steps: int = 8
    guidance: float = 1.0
    shift: float = 3.0
    lead_s: float = 2.0  # skip the model's intro
    tail_s: float = 4.0  # generated past the loop and dropped: the model likes to fade out
    vae_chunk: int = 256  # latent frames per VAE tile; the default 1024 asks for 8.5 GB on a 8 GB GPU


@dataclasses.dataclass
class BgmRequest:
    prompt: str
    out: str
    seconds: float = 30.0  # loop length; snapped to whole bars of `bpm`
    bpm: int = 90
    key: str = ""
    seed: int = 1
    crossfade_s: float = 2.0
    target_lufs: float = -16.0
    master: bool = False
    source: str = ""  # WAV whose melody and structure to keep
    source_strength: float = 0.5  # share of diffusion steps that see the source


@dataclasses.dataclass
class BgmResult:
    status: str = "ok"  # ok | not_installed | no_runtime | invalid_request | runtime_failed
    message: str = ""
    out: str = ""
    loop_seconds: float = 0.0
    generate_seconds: float = 0.0
    vram_baseline_mib: int = 0
    vram_peak_mib: int = 0
    loudness_lufs: float = -120.0
    peak_dbfs: float = -120.0


class BgmGenerator:
    def __init__(self, config: BgmConfig | None = None):
        self.config = config or BgmConfig()
        self.root = self.config.cache_root or yunreal.model_cache_root()
        self.pack = yunreal.load_manifest()["packs"][PACK]
        self.dir = os.path.join(self.root, self.pack["install_dir"])
        self.exe = os.path.join(self.dir, "runtime", "build", "ace-synth.exe" if os.name == "nt" else "ace-synth")

    def close(self):
        pass  # the runtime is one process per request and frees its VRAM on exit

    # -- runtime -----------------------------------------------------------------------------------
    def build(self):
        yunreal.check_root(self.root)
        rt = self.pack["x_runtime"]
        src, bld = os.path.join(self.dir, "runtime", "src"), os.path.join(self.dir, "runtime", "build")
        env = _toolchain_env()

        def run(*cmd, cwd=None):
            # CreateProcess looks programs up in the parent's PATH, so resolve against the toolchain env.
            exe = shutil.which(cmd[0], path=next((v for k, v in env.items() if k.upper() == "PATH"), None))
            if not exe:
                raise RuntimeError(f"{cmd[0]} not found (needs Visual Studio C++ tools with CMake, and git)")
            subprocess.run([exe, *cmd[1:]], cwd=cwd, env=env, check=True)

        if not os.path.isdir(os.path.join(src, ".git")):
            run("git", "clone", "-q", "--no-checkout", rt["repo"], src)
        run("git", "-c", "core.longpaths=true", "checkout", "-q", rt["commit"], cwd=src)
        run("git", "-c", "core.longpaths=true", "submodule", "update", "--init", "-q", cwd=src)
        got = subprocess.run(["git", "rev-parse", "HEAD"], cwd=os.path.join(src, "ggml"), env=env,
                             capture_output=True, text=True, check=True).stdout.strip()
        if got != rt["ggml_commit"]:
            raise RuntimeError(f"ggml submodule at {got}, pinned {rt['ggml_commit']}")
        run("cmake", "-S", src, "-B", bld, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
            "-DGGML_VULKAN=ON", "-DGGML_CUDA=OFF")
        run("cmake", "--build", bld, "--target", "ace-synth")

    # -- generation --------------------------------------------------------------------------------
    def generate(self, req: BgmRequest) -> BgmResult:
        if yunreal.status(PACK, self.pack, self.root)["installed"] is False:
            return BgmResult("not_installed", "run: python -P scripts/yunreal.py setup --packs pack:bgm")
        if not os.path.isfile(self.exe):
            return BgmResult("no_runtime", "run: python -P scripts/bgm_gen.py --build")
        if not os.path.isfile(os.path.join(self.dir, self.config.dit)):
            return BgmResult("not_installed", "run: python -P scripts/yunreal.py setup --packs pack:bgm --with-optional")
        if req.source and not os.path.isfile(req.source):
            return BgmResult("invalid_request", f"source not found: {req.source}")
        if not req.prompt.strip() or not (4 <= req.seconds <= 240) or not (40 <= req.bpm <= 220) \
                or not (0.1 <= req.crossfade_s <= req.seconds / 2):
            return BgmResult("invalid_request", "prompt / seconds (4-240) / bpm (40-220) / crossfade out of range")
        bar = 240.0 / req.bpm  # 4/4
        loop_s = max(1, round(req.seconds / bar)) * bar
        lead_s = self.config.lead_s
        total_s = math.ceil(lead_s + loop_s + req.crossfade_s + self.config.tail_s)
        request = {"synth_model": self.config.dit, "caption": req.prompt + ", instrumental, loopable",
                   "lyrics": "[Instrumental]", "bpm": req.bpm, "duration": total_s, "timesignature": "4",
                   "inference_steps": self.config.steps, "guidance_scale": self.config.guidance, "shift": self.config.shift,
                   "seed": req.seed, "output_format": "wav32"}  # 16/24-bit output hard-clips the top samples
        if req.key:
            request["keyscale"] = req.key
        with tempfile.TemporaryDirectory(prefix="yr_bgm_") as tmp:
            cmd = [self.exe, "--models", self.dir, "--vae-chunk", str(self.config.vae_chunk)]
            if req.source:
                src = os.path.join(tmp, "src", "source.wav")  # not in tmp itself: outputs are found there
                tile_loop(req.source, src, lead_s, total_s)
                request.update(task_type="cover-nofsq", audio_cover_strength=req.source_strength)
                cmd += ["--src-audio", src, "--ref-audio", src]
            rq = os.path.join(tmp, "req.json")
            with open(rq, "w", encoding="utf-8") as f:
                json.dump(request, f)
            mon = _VramMonitor()
            t0 = time.perf_counter()
            with mon:
                p = subprocess.run(cmd + ["--request", rq], cwd=tmp,
                                   capture_output=True, text=True, errors="replace")
            dt = time.perf_counter() - t0
            wavs = [n for n in os.listdir(tmp) if n.lower().endswith(".wav")]
            if p.returncode != 0 or not wavs:
                return BgmResult("runtime_failed", f"exit {p.returncode}: {p.stderr[-2000:]}")
            left, right, rate = read_wav_f32(os.path.join(tmp, wavs[0]))
        left, right = make_loop(left, right, rate, lead_s, loop_s, req.crossfade_s, 60.0 / req.bpm)
        if req.master:
            lufs, peak = master(left, right, rate, req.target_lufs)
        else:
            lufs, peak = normalize(left, right, rate, req.target_lufs)
        write_wav16(req.out, left, right, rate)
        return BgmResult("ok", "", os.path.abspath(req.out), round(len(left) / rate, 3), round(dt, 2),
                         mon.baseline, mon.peak, round(lufs, 2), round(peak, 2))


# -- audio maths (stdlib only) ---------------------------------------------------------------------
def read_wav_f32(path):
    """Stereo 32-bit float WAV (the stdlib wave module reads integer PCM only)."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise RuntimeError("not a RIFF WAV")
    pos, fmt, pcm = 12, None, None
    while pos + 8 <= len(data):
        tag, size = data[pos:pos + 4], struct.unpack_from("<I", data, pos + 4)[0]
        body = data[pos + 8:pos + 8 + size]
        if tag == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", body)
        elif tag == b"data":
            pcm = body
        pos += 8 + size + (size & 1)
    if not fmt or pcm is None or fmt[0] not in (3, 0xFFFE) or fmt[1] != 2 or fmt[5] != 32:
        raise RuntimeError(f"expected 32-bit float stereo, got fmt {fmt}")
    x = array.array("f", pcm[:len(pcm) // 8 * 8])
    return list(x[0::2]), list(x[1::2]), fmt[2]


def write_wav16(path, left, right, rate):
    pcm = array.array("h", bytes(4 * len(left)))
    pcm[0::2] = array.array("h", (max(-32767, min(32767, round(v * 32767))) for v in left))
    pcm[1::2] = array.array("h", (max(-32767, min(32767, round(v * 32767))) for v in right))
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm.tobytes())


def tile_loop(path, out, lead_s, total_s):
    """Repeat a 16-bit stereo loop to total_s, starting lead_s before its start, so that the loop cut
    from the result at lead_s lines up with the source."""
    with wave.open(path, "rb") as w:
        if w.getnchannels() != 2 or w.getsampwidth() != 2:
            raise RuntimeError("source must be a 16-bit stereo WAV")
        rate, pcm = w.getframerate(), w.readframes(w.getnframes())
    if not pcm:
        raise RuntimeError("source is empty")
    size, lead = int(total_s * rate) * 4, int(lead_s * rate) * 4
    start = -lead % len(pcm)
    data = (pcm * ((start + size) // len(pcm) + 1))[start:start + size]
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with wave.open(out, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(data)


def _envelope(x, rate):
    hop = int(rate * RATE_HOP_S)
    return [math.sqrt(sum(v * v for v in x[i:i + hop]) / hop) for i in range(0, len(x) - hop + 1, hop)], hop


def make_loop(left, right, rate, lead_s, loop_s, crossfade_s, beat_s):
    """Cut a loop of about loop_s starting at lead_s. The length is searched within +-half a beat for
    the best match of the loudness envelope after the loop end with the one after the loop start, then
    the continuation past the end is equal-power crossfaded into the head, so the last sample is
    followed by what originally followed it."""
    env, hop = _envelope([(a + b) * 0.5 for a, b in zip(left, right)], rate)
    start, fade = int(lead_s * rate), int(crossfade_s * rate)
    s, m = start // hop, fade // hop
    head = env[s:s + m]
    want, reach = round(loop_s * rate / hop), round(0.5 * beat_s * rate / hop)

    def score(n):
        tail = env[s + n:s + n + m]
        if len(tail) < m:
            return -1e9
        mh, mt = sum(head) / m, sum(tail) / m
        num = sum((a - mh) * (b - mt) for a, b in zip(head, tail))
        den = math.sqrt(sum((a - mh) ** 2 for a in head) * sum((b - mt) ** 2 for b in tail)) or 1.0
        return num / den - abs(n - want) * 1e-4

    n = max(range(want - reach, want + reach + 1), key=score) * hop
    if start + n + fade > len(left):
        raise RuntimeError("generated audio is shorter than the loop + crossfade")

    def cut(x):
        out = x[start:start + n]
        for i in range(fade):
            t = 0.5 * math.pi * i / fade
            out[i] = out[i] * math.sin(t) + x[start + n + i] * math.cos(t)
        return out

    return cut(left), cut(right)


def _k_weight(x, rate):
    """ITU-R BS.1770-4 K-weighting (same design as engine/audio_gen/src/wav_gate.cpp)."""
    g, fc, q = 3.99984385397, 1681.974450955533, 0.7071752369554196
    a, w0 = 10 ** (g / 40), 2 * math.pi * fc / rate
    al, cw = math.sin(w0) / (2 * q), math.cos(w0)
    sa = 2 * math.sqrt(a) * al
    a0 = (a + 1) - (a - 1) * cw + sa
    stages = [(a * ((a + 1) + (a - 1) * cw + sa) / a0, -2 * a * ((a - 1) + (a + 1) * cw) / a0,
               a * ((a + 1) + (a - 1) * cw - sa) / a0, 2 * ((a - 1) - (a + 1) * cw) / a0,
               ((a + 1) - (a - 1) * cw - sa) / a0)]
    fc, q = 38.13547087602444, 0.5003270373238773
    w0 = 2 * math.pi * fc / rate
    al, cw = math.sin(w0) / (2 * q), math.cos(w0)
    a0 = 1 + al
    stages.append(((1 + cw) / 2 / a0, -(1 + cw) / a0, (1 + cw) / 2 / a0, -2 * cw / a0, (1 - al) / a0))
    for b0, b1, b2, a1, a2 in stages:
        z1 = z2 = 0.0
        y = [0.0] * len(x)
        for i, v in enumerate(x):
            o = b0 * v + z1
            z1 = b1 * v - a1 * o + z2
            z2 = b2 * v - a2 * o
            y[i] = o
        x = y
    return x


def loudness_lufs(left, right, rate):
    z = [a * a + b * b for a, b in zip(_k_weight(left, rate), _k_weight(right, rate))]
    block = int(0.4 * rate)
    hop = block // 4
    blocks = [sum(z[i:i + block]) / block for i in range(0, max(1, len(z) - block + 1), hop)]

    def lufs(ms):
        return -0.691 + 10 * math.log10(max(ms, 1e-20))

    gated = [b for b in blocks if lufs(b) > -70]
    if not gated:
        return -120.0
    rel = lufs(sum(gated) / len(gated)) - 10
    gated = [b for b in gated if lufs(b) > rel]
    return lufs(sum(gated) / len(gated))


def normalize(left, right, rate, target_lufs, ceiling_dbfs=-1.5):
    """Remove DC, then one linear gain to target_lufs, lowered if the peak would pass the ceiling."""
    for x in (left, right):
        dc = sum(x) / len(x)
        x[:] = [v - dc for v in x]
    lufs = loudness_lufs(left, right, rate)
    peak = max(max(map(abs, left)), max(map(abs, right)), 1e-9)
    gain = min(10 ** ((target_lufs - lufs) / 20), 10 ** (ceiling_dbfs / 20) / peak) if lufs > -70 else 1.0
    for x in (left, right):
        x[:] = [v * gain for v in x]
    return lufs + 20 * math.log10(gain), 20 * math.log10(peak * gain)


# -- mastering (optional) ---------------------------------------------------------------------------
def _biquad(x, b0, b1, b2, a1, a2):
    z1 = z2 = 0.0
    y = [0.0] * len(x)
    for i, v in enumerate(x):
        o = b0 * v + z1
        z1 = b1 * v - a1 * o + z2
        z2 = b2 * v - a2 * o
        y[i] = o
    return y


def _eq(x, rate, low_cut_hz=30.0, shelf_hz=9000.0, shelf_db=2.0):
    """RBJ high-pass + high shelf, warmed up on the loop's own tail so the seam stays continuous."""
    warm = min(len(x), rate)
    y = x[-warm:] + x
    w = 2 * math.pi * low_cut_hz / rate
    al, cw = math.sin(w) / math.sqrt(2), math.cos(w)
    a0 = 1 + al
    y = _biquad(y, (1 + cw) / 2 / a0, -(1 + cw) / a0, (1 + cw) / 2 / a0, -2 * cw / a0, (1 - al) / a0)
    a, w = 10 ** (shelf_db / 40), 2 * math.pi * shelf_hz / rate
    cw = math.cos(w)
    sa = 2 * math.sqrt(a) * math.sin(w) / math.sqrt(2)
    a0 = (a + 1) - (a - 1) * cw + sa
    y = _biquad(y, a * ((a + 1) + (a - 1) * cw + sa) / a0, -2 * a * ((a - 1) + (a + 1) * cw) / a0,
                a * ((a + 1) + (a - 1) * cw - sa) / a0, 2 * ((a - 1) - (a + 1) * cw) / a0,
                ((a + 1) - (a - 1) * cw - sa) / a0)
    return y[warm:]


def true_peak_envelope(x, phases=4, half=8):
    """|x| maximum over 4x windowed-sinc oversampling, per input sample (the file is treated as a loop)."""
    n = len(x)
    ext = x[-half:] + x + x[:half]
    env = [abs(v) for v in x]
    for p in range(1, phases):
        taps = []
        for k in range(-half + 1, half + 1):
            t = k - p / phases
            taps.append(math.sin(math.pi * t) / (math.pi * t) * (0.5 + 0.5 * math.cos(math.pi * t / half)))
        g = sum(taps)
        taps = [c / g for c in taps]
        for i in range(n):
            v = abs(sum(map(operator.mul, taps, ext[i + 1:i + 1 + 2 * half])))
            if v > env[i]:
                env[i] = v
    return env


def _limiter_gain(env, rate, ceiling, lookahead_s=0.005, release_s=0.08):
    """Circular lookahead limiter: never above ceiling / env, no step larger than the lookahead ramp."""
    n, w = len(env), max(1, int(lookahead_s * rate))
    req = [min(1.0, ceiling / e) if e > 0 else 1.0 for e in env]
    ext = req[-w:] + req + req[:w]
    hold, q = [0.0] * n, collections.deque()
    for j, v in enumerate(ext):  # minimum over [i - w, i + w]
        while q and ext[q[-1]] >= v:
            q.pop()
        q.append(j)
        i = j - 2 * w
        if i >= 0:
            while q[0] < i:
                q.popleft()
            hold[i] = ext[q[0]]
    k, g = 1.0 - math.exp(-1.0 / (release_s * rate)), 1.0
    for _ in range(2):  # second pass carries the release state across the loop point
        for i in range(n):
            g = min(hold[i], g + (1.0 - g) * k)
            req[i] = g
    acc = sum(req[n - w:])
    out = [0.0] * n
    for i in range(n):
        acc += req[i] - req[i - w]
        out[i] = min(1.0, acc / w)
    return out


def master(left, right, rate, target_lufs, ceiling_dbtp=-1.0):
    """EQ, L/R balance (at most 1.5 dB), gain to target_lufs and a true-peak limiter. In place."""
    for x in (left, right):
        dc = sum(x) / len(x)
        x[:] = _eq([v - dc for v in x], rate)
    el, er = (math.sqrt(sum(v * v for v in x) / len(x)) for x in (left, right))
    if el > 0 and er > 0:
        half_db = max(-1.5, min(1.5, 10 * math.log10(er / el)))
        for x, sign in ((left, 1), (right, -1)):
            g = 10 ** (sign * half_db / 20)
            x[:] = [v * g for v in x]
    lufs = loudness_lufs(left, right, rate)
    if lufs <= -70:
        return lufs, -120.0
    env = list(map(max, true_peak_envelope(left), true_peak_envelope(right)))
    ceiling = 10 ** ((ceiling_dbtp - 0.1) / 20)  # margin for the gain ramp between samples
    gain = 10 ** ((target_lufs - lufs) / 20)
    for _ in range(3):  # limiting takes some loudness back out
        g = [v * gain for v in _limiter_gain([e * gain for e in env], rate, ceiling)]
        l, r = list(map(operator.mul, left, g)), list(map(operator.mul, right, g))
        lufs = loudness_lufs(l, r, rate)
        if abs(lufs - target_lufs) < 0.1:
            break
        gain *= 10 ** ((target_lufs - lufs) / 20)
    left[:], right[:] = l, r
    peak = max(max(map(abs, left)), max(map(abs, right)), 1e-9)
    return lufs, 20 * math.log10(peak)


# -- helpers ---------------------------------------------------------------------------------------
class _VramMonitor:
    """Total GPU memory (WDDM reports no per-process figure) polled while the runtime runs."""

    def __init__(self):
        self.baseline = self.peak = 0

    def _read(self):
        try:
            out = subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"],
                                 capture_output=True, text=True, timeout=10).stdout
            return int(out.split()[0])
        except (OSError, ValueError, IndexError, subprocess.TimeoutExpired):
            return 0

    def __enter__(self):
        self.baseline = self.peak = self._read()
        self._stop = threading.Event()

        def poll():
            while not self._stop.wait(0.1):
                self.peak = max(self.peak, self._read())

        self._t = threading.Thread(target=poll, daemon=True)
        self._t.start()
        return self

    def __exit__(self, *exc):
        self._stop.set()
        self._t.join()


def _toolchain_env():
    env = dict(os.environ)
    if os.name != "nt":
        return env
    vswhere = os.path.expandvars(r"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe")
    vs = subprocess.run([vswhere, "-latest", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                         "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
    bat = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
    out = subprocess.run(f'cmd /s /c ""{bat}" >nul 2>&1 && set"', capture_output=True, text=True,
                         errors="replace", check=True).stdout
    env = dict(line.split("=", 1) for line in out.splitlines() if "=" in line[1:])
    if not env.get("VULKAN_SDK"):
        sdks = os.path.join(yunreal.local_root(), "VulkanSDK")
        if os.path.isdir(sdks) and os.listdir(sdks):
            env["VULKAN_SDK"] = os.path.join(sdks, sorted(os.listdir(sdks))[-1])
    return env


def self_test():
    rate = 8000
    tone = [0.5 * math.sin(2 * math.pi * 220 * i / rate) * (1.0 if (i // (rate // 2)) % 2 == 0 else 0.3)
            for i in range(rate * 20)]
    l, r = make_loop(list(tone), list(tone), rate, 2.0, 8.0, 1.0, 0.5)
    assert abs(len(l) / rate - 8.0) <= 0.25, len(l) / rate
    step = max(abs(tone[i + 1] - tone[i]) for i in range(len(tone) - 1))
    assert abs(l[0] - l[-1]) <= step * 1.5, (l[0], l[-1])
    lufs, peak = normalize(l, r, rate, -20.0)
    assert abs(lufs + 20.0) < 0.1 and peak <= -1.5 + 1e-6, (lufs, peak)
    assert abs(loudness_lufs(l, r, rate) - lufs) < 0.1
    with tempfile.TemporaryDirectory() as tmp:
        p = os.path.join(tmp, "f.wav")
        body = array.array("f", [0.5, -1.25] * 4).tobytes()  # over full scale survives
        with open(p, "wb") as f:
            f.write(b"RIFF" + struct.pack("<I", 36 + len(body)) + b"WAVEfmt " +
                    struct.pack("<IHHIIHH", 16, 3, 2, rate, rate * 8, 8, 32) + b"data" +
                    struct.pack("<I", len(body)) + body)
        assert read_wav_f32(p) == ([0.5] * 4, [-1.25] * 4, rate)
    loud = [0.999 if i % 800 == 0 else 0.001 for i in range(rate * 2)]
    _, peak = normalize(loud, list(loud), rate, -10.0)
    assert peak <= -1.5 + 1e-6, peak
    sine = [0.9 * math.sin(2 * math.pi * 2000.0 * i / rate + 0.7) for i in range(rate * 4)]
    ml, mr = list(sine), [0.7 * v for v in sine]
    lufs, peak = master(ml, mr, rate, -8.0)
    tp = max(max(true_peak_envelope(ml)), max(true_peak_envelope(mr)))
    assert 20 * math.log10(tp) <= -1.0 + 1e-3 and peak <= -1.0, (lufs, peak, 20 * math.log10(tp))
    ql, qr = [0.1 * v for v in sine], [0.07 * v for v in sine]
    lufs, _ = master(ql, qr, rate, -20.0)
    assert abs(lufs + 20.0) < 0.1 and max(qr) / max(ql) > 0.8, (lufs, max(qr) / max(ql))
    with tempfile.TemporaryDirectory() as tmp:
        a, b = os.path.join(tmp, "a.wav"), os.path.join(tmp, "b.wav")
        ramp = [i / 1000 for i in range(100)]
        write_wav16(a, ramp, ramp, 100)
        tile_loop(a, b, 0.25, 2.0)
        with wave.open(b, "rb") as w:
            got = array.array("h", w.readframes(w.getnframes()))[0::2]
        assert len(got) == 200 and list(got[25:125]) == [round(v * 32767) for v in ramp], len(got)
    print("bgm_gen self-test: ok")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", action="store_true", help="clone + build the pinned acestep.cpp runtime")
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--prompt")
    ap.add_argument("--out")
    ap.add_argument("--seconds", type=float, default=30.0)
    ap.add_argument("--bpm", type=int, default=90)
    ap.add_argument("--key", default="")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--quality", choices=sorted(PRESETS), default="turbo")
    ap.add_argument("--master", action="store_true", help="EQ, stereo balance, -16 LUFS, -1 dBTP limiter")
    ap.add_argument("--source", default="", help="keep this WAV's melody and re-render its timbre")
    ap.add_argument("--source-strength", type=float, default=0.5)
    ap.add_argument("--json", help="write the result here")
    a = ap.parse_args(argv)
    if a.self_test:
        return self_test()
    gen = BgmGenerator(BgmConfig(**PRESETS[a.quality]))
    try:
        if a.build:
            gen.build()
            print(f"runtime: {gen.exe}")
        if not a.prompt:
            return 0 if a.build else 2
        if not a.out:
            ap.error("--out is required with --prompt")
        res = gen.generate(BgmRequest(a.prompt, a.out, a.seconds, a.bpm, a.key, a.seed, master=a.master,
                                      source=a.source, source_strength=a.source_strength))
    except (yunreal.SetupError, OSError, RuntimeError, subprocess.CalledProcessError) as e:
        print(e, file=sys.stderr)
        return 1
    finally:
        gen.close()
    text = json.dumps(dataclasses.asdict(res), indent=1)
    print(text)
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            f.write(text)
    return 0 if res.status == "ok" else 1


if __name__ == "__main__":
    sys.exit(main())
