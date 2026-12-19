"""Phase B1: proc:leaves before/after waveform + spectrogram sheet (numpy + Pillow only).

Usage: python plot_leaves.py <wav_dir> <out.jpg>
  <wav_dir>/leaves_{before,after}_{calm,breeze,windy}.wav (audio.preview_procedural, 48 kHz stereo)
"""

import sys
import wave
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROWS = ["calm", "breeze", "windy"]
COLS = ["before", "after"]
W, WAVE_H, SPEC_H, PAD = 760, 90, 260, 36
FMAX = 16000.0


def read_wav(path):
    with wave.open(str(path), "rb") as w:
        rate, ch = w.getframerate(), w.getnchannels()
        x = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float32) / 32768.0
    return x.reshape(-1, ch).mean(axis=1), rate


def spectrogram(x, rate, n=1024, hop=256):
    win = np.hanning(n).astype(np.float32)
    frames = 1 + (len(x) - n) // hop
    idx = np.arange(n)[None, :] + hop * np.arange(frames)[:, None]
    mag = np.abs(np.fft.rfft(x[idx] * win, axis=1))
    db = 20.0 * np.log10(mag + 1e-7)
    freqs = np.fft.rfftfreq(n, 1.0 / rate)
    return db[:, freqs <= FMAX].T  # (freq, time)


def colormap(v):
    # Dark blue -> teal -> yellow (perceptually ordered, readable in print).
    stops = np.array([[10, 12, 40], [30, 70, 140], [40, 150, 150], [150, 200, 90], [250, 230, 90]], np.float32)
    t = np.clip(v, 0.0, 1.0) * (len(stops) - 1)
    i = np.minimum(t.astype(int), len(stops) - 2)
    f = (t - i)[..., None]
    return (stops[i] * (1 - f) + stops[i + 1] * f).astype(np.uint8)


def panel(x, rate, top_db):
    img = Image.new("RGB", (W, WAVE_H + SPEC_H), "white")
    d = ImageDraw.Draw(img)
    # Waveform: per-column min/max envelope.
    cols = np.array_split(x, W)
    mid = WAVE_H / 2
    for c, seg in enumerate(cols):
        if len(seg):
            d.line([(c, mid - seg.max() * mid * 0.95), (c, mid - seg.min() * mid * 0.95)], fill=(37, 125, 224))
    d.line([(0, mid), (W, mid)], fill=(200, 200, 200))
    s = spectrogram(x, rate)
    s = (s - (top_db - 75.0)) / 75.0  # 75 dB range under the sheet's loudest bin
    rgb = colormap(s[::-1])
    spec = Image.fromarray(rgb).resize((W, SPEC_H), Image.BILINEAR)
    img.paste(spec, (0, WAVE_H))
    return img


def main():
    wav_dir, out = Path(sys.argv[1]), Path(sys.argv[2])
    try:
        font = ImageFont.truetype("malgun.ttf", 16)
        small = ImageFont.truetype("malgun.ttf", 13)
    except OSError:
        font = small = ImageFont.load_default()
    sheet = Image.new("RGB", (PAD + len(COLS) * (W + PAD), PAD + len(ROWS) * (WAVE_H + SPEC_H + PAD)), "white")
    d = ImageDraw.Draw(sheet)
    clips = {(c, r): read_wav(wav_dir / f"leaves_{c}_{r}.wav") for c in COLS for r in ROWS}
    top_db = max(float(np.percentile(spectrogram(x, rate), 99.9)) for x, rate in clips.values())
    for ci, col in enumerate(COLS):
        title = "이전 (흰 잡음 대역 + 공명 핑)" if col == "before" else "이후 (돌풍 따라 잎 접촉 알갱이)"
        d.text((PAD + ci * (W + PAD), 8), title, fill=(25, 25, 25), font=font)
        for ri, row in enumerate(ROWS):
            x, rate = clips[(col, row)]
            y = PAD + ri * (WAVE_H + SPEC_H + PAD)
            sheet.paste(panel(x, rate, top_db), (PAD + ci * (W + PAD), y))
            spec = np.abs(np.fft.rfft(x)) ** 2
            f = np.fft.rfftfreq(len(x), 1.0 / rate)
            centroid = float((spec * f).sum() / spec.sum())
            rms = float(np.sqrt((x**2).mean()))
            label = f"{row}  RMS {20*np.log10(rms):.1f} dBFS  무게중심 {centroid/1000:.1f} kHz  (세로 0-16 kHz, 가로 12 s)"
            d.text((PAD + ci * (W + PAD), y + WAVE_H + SPEC_H + 4), label, fill=(102, 102, 102), font=small)
    sheet.save(out, quality=90)


if __name__ == "__main__":
    main()
