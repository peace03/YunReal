"""Own minimal stand-ins for packages the upstream TTS code imports but the pack does not install.

Why: the upstream requirement lists pull in copyleft code (librosa -> soxr LGPL-2.1, soundfile ->
libsndfile LGPL, x-transformers -> einx -> frozendict LGPL-3.0) or training-only packages (lightning,
modelscope). Only the few functions inference calls are provided here, written from the public
definitions of those operations. `install()` must run before the upstream modules are imported.
"""
from __future__ import annotations

import importlib.machinery
import logging
import sys
import types
import wave

import numpy as np


def read_wav(path):
    """PCM 16/32-bit or float WAV -> (float32 mono, rate)."""
    with wave.open(str(path), "rb") as w:
        sr, ch, sw, n = w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes()
        raw = w.readframes(n)
    if sw == 2:
        x = np.frombuffer(raw, "<i2").astype(np.float32) / 32768.0
    elif sw == 4:
        x = np.frombuffer(raw, "<i4").astype(np.float32) / 2147483648.0
    else:
        raise ValueError(f"{path}: {8 * sw}-bit WAV is not supported (use 16-bit PCM)")
    return (x.reshape(-1, ch).mean(axis=1) if ch > 1 else x), sr


def write_wav(path, x, sr):
    x = np.asarray(x, np.float32).reshape(-1)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(int(sr))
        w.writeframes((np.clip(x, -1.0, 1.0) * 32767.0).round().astype("<i2").tobytes())


def resample(x, orig_sr, target_sr):
    from math import gcd
    from scipy.signal import resample_poly
    if int(orig_sr) == int(target_sr):
        return np.asarray(x, np.float32)
    g = gcd(int(orig_sr), int(target_sr))
    return resample_poly(x, int(target_sr) // g, int(orig_sr) // g).astype(np.float32)


def _hz_to_mel(f):  # Slaney auditory-toolbox scale (linear below 1 kHz, log above)
    f = np.asarray(f, np.float64)
    mel = f / (200.0 / 3)
    log_step = np.log(6.4) / 27.0
    return np.where(f >= 1000.0, 15.0 + np.log(np.maximum(f, 1e-9) / 1000.0) / log_step, mel)


def _mel_to_hz(m):
    m = np.asarray(m, np.float64)
    log_step = np.log(6.4) / 27.0
    return np.where(m >= 15.0, 1000.0 * np.exp(log_step * (m - 15.0)), m * (200.0 / 3))


def mel_filter(sr, n_fft, n_mels=128, fmin=0.0, fmax=None):
    """Triangular, area-normalised mel filter bank, shape (n_mels, 1 + n_fft // 2)."""
    fmax = fmax or sr / 2
    freqs = np.linspace(0.0, sr / 2, 1 + n_fft // 2)
    edges = _mel_to_hz(np.linspace(_hz_to_mel(fmin), _hz_to_mel(fmax), n_mels + 2))
    lower = (freqs[None, :] - edges[:-2, None]) / (edges[1:-1] - edges[:-2])[:, None]
    upper = (edges[2:, None] - freqs[None, :]) / (edges[2:] - edges[1:-1])[:, None]
    w = np.maximum(0.0, np.minimum(lower, upper))
    return (w * (2.0 / (edges[2:] - edges[:-2]))[:, None]).astype(np.float32)


def _module(name, **attrs):
    m = types.ModuleType(name)
    m.__spec__ = importlib.machinery.ModuleSpec(name, None)  # libraries probe with find_spec
    m.__dict__.update(attrs)
    sys.modules[name] = m
    if "." in name:
        parent, child = name.rsplit(".", 1)
        if parent in sys.modules:
            setattr(sys.modules[parent], child, m)
    return m


def _librosa():
    def load(path, sr=22050, mono=True, **_):
        x, r = read_wav(path)
        return (x, r) if sr is None else (resample(x, r, sr), sr)

    def mel(*, sr, n_fft, n_mels=128, fmin=0.0, fmax=None, **_):
        return mel_filter(sr, n_fft, n_mels, fmin, fmax)

    _module("librosa", load=load, resample=lambda y, orig_sr, target_sr, **_: resample(y, orig_sr, target_sr))
    _module("librosa.filters", mel=mel)


def _soundfile():
    def read(path, **_):
        return read_wav(path)

    _module("soundfile", read=read, write=lambda p, x, sr, **_: write_wav(p, x, sr))


def _x_transformers():
    import torch

    class RotaryEmbedding(torch.nn.Module):
        def __init__(self, dim, base=10000.0):
            super().__init__()
            self.register_buffer("inv_freq", 1.0 / (base ** (torch.arange(0, dim, 2).float() / dim)))

        def forward_from_seq_len(self, seq_len):
            t = torch.arange(seq_len, device=self.inv_freq.device).type_as(self.inv_freq)
            f = torch.outer(t, self.inv_freq)
            return f.repeat_interleave(2, dim=-1)[None], 1.0

    def apply_rotary_pos_emb(t, freqs, scale=1):
        dtype, n, rot = t.dtype, t.shape[-2], freqs.shape[-1]
        freqs = freqs[:, -n:, :]
        if torch.is_tensor(scale):
            scale = scale[:, -n:, :]
        if t.ndim == 4 and freqs.ndim == 3:
            freqs = freqs[:, None]
            if torch.is_tensor(scale):
                scale = scale[:, None]
        with torch.autocast("cuda", enabled=False):
            head, tail = t[..., :rot], t[..., rot:]
            pairs = head.reshape(*head.shape[:-1], -1, 2)
            turned = torch.stack((-pairs[..., 1], pairs[..., 0]), dim=-1).reshape(head.shape)
            out = head * freqs.cos() * scale + turned * freqs.sin() * scale
        return torch.cat((out, tail), dim=-1).type(dtype)

    _module("x_transformers")
    _module("x_transformers.x_transformers", RotaryEmbedding=RotaryEmbedding, apply_rotary_pos_emb=apply_rotary_pos_emb)


def install(backend):
    """backend: 'cosyvoice3' | 'qwen3'."""
    if backend == "qwen3":
        _librosa()
        _soundfile()
        _module("sox", Transformer=None)  # only the (unused) 25 Hz tokenizer calls it
    elif backend == "cosyvoice3":
        _librosa()
        _x_transformers()

        def _no_download(*_a, **_k):
            raise RuntimeError("pack:tts-ko is offline: model files must come from `yunreal setup`")

        _module("modelscope", snapshot_download=_no_download)
        import matcha  # noqa: F401 - parent first, so the stub is also reachable as matcha.utils
        _module("matcha.utils")  # upstream __init__ imports the training stack
        sys.modules["matcha.utils"].__path__ = []
        _module("matcha.utils.pylogger", get_pylogger=logging.getLogger)
        # hifi-gan helpers without the matplotlib plotting that shares their upstream module
        _module("matcha.hifigan.xutils", get_padding=lambda k, d=1: (k * d - d) // 2,
                init_weights=lambda m, mean=0.0, std=0.01: None)  # weights are loaded from the checkpoint
    else:
        raise ValueError(f"unknown backend {backend}")
