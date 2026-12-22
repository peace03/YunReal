# Item 226: v1 / v2 / v2.1 metrics (same definitions as phase_f1/tools/f1_analyze.py, imported from it) and
# v2 vs v2.1 spectrogram sheets, from the WAVs of the hidden test "f1b measure".
#   python -I -c "..." is not needed: python -P docs/experiments/phase_f1b/tools/f1b_analyze.py --wav <dir>
import argparse
import importlib.util
import json
import os

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
F1B = os.path.dirname(HERE)
spec = importlib.util.spec_from_file_location("f1a", os.path.join(F1B, "..", "phase_f1", "tools", "f1_analyze.py"))
f1a = importlib.util.module_from_spec(spec)
spec.loader.exec_module(f1a)


def clips(root, prefix):
    out = []
    for s in range(1, 6):
        p = os.path.join(root, f"{prefix}_s{s}.wav")
        if os.path.isfile(p):
            out.append(f1a.read_wav(p))
    return out


def spectrogram(x, sr, width, height, seconds):
    p = f1a.stft_power(np.pad(x, (0, max(0, int(seconds * sr) - len(x)))))
    db = 10 * np.log10(p + 1e-12)
    db = np.clip((db - (db.max() - 80)) / 80, 0, 1)
    freqs = np.fft.rfftfreq(f1a.NFFT, 1 / sr)
    rows = np.geomspace(40, 20000, height)[::-1]
    idx = np.clip(np.searchsorted(freqs, rows), 0, len(freqs) - 1)
    cols = np.linspace(0, len(db) - 1, width).astype(int)
    v = db[cols][:, idx].T
    rgb = np.stack([np.clip(v * 2.2, 0, 1), np.clip(v * 2 - 0.6, 0, 1), np.clip(0.55 - np.abs(v - 0.35) * 1.2 + (v - 0.8) * 3, 0, 1)], -1)
    return Image.fromarray((rgb * 255).astype(np.uint8))


def sheet(root, names, path, seeds=(1,)):
    w, h, gap = 520, 150, 16
    img = Image.new("RGB", (w * 2 + gap, len(names) * len(seeds) * (h + gap)), (24, 24, 24))
    d = ImageDraw.Draw(img)
    y = 0
    for name in names:
        for s in seeds:
            pair = [f1a.read_wav(os.path.join(root, f"{t}_{name}{'' if name.startswith('modal_') else f'_s{s}'}.wav" if not name.startswith("modal_") else f"{t}_{name}.wav")) for t in ("v2", "v21")]
            seconds = max(len(x) / sr for x, sr in pair)
            for col, ((x, sr), tag) in enumerate(zip(pair, ("v2", "v2.1"))):
                img.paste(spectrogram(x, sr, w, h, seconds), (col * (w + gap), y + gap))
                d.text((col * (w + gap) + 4, y + 2), f"{tag} {name} s{s} ({seconds:.2f}s)", fill=(255, 255, 255))
            y += h + gap
    img.save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav", required=True)
    ap.add_argument("--shots", default=os.path.join(F1B, "shots"))
    a = ap.parse_args()
    names = sorted({f[3:-7] for f in os.listdir(a.wav) if f.startswith("v2_") and f.endswith("_s1.wav")})
    res = {}
    for n in names:
        res[n] = {t: f1a.group_metrics(c) for t in ("v1", "v2", "v21") if (c := clips(a.wav, f"{t}_{n}"))}
    for m in sorted({f[len("v2_modal_"):-4] for f in os.listdir(a.wav) if f.startswith("v2_modal_")}):
        res["modal_" + m] = {}
        for t in ("v2", "v21"):
            x, sr = f1a.read_wav(os.path.join(a.wav, f"{t}_modal_{m}.wav"))
            res["modal_" + m][t] = f1a.clip_metrics(x, sr)[0]
    with open(os.path.join(F1B, "results", "f1b_metrics.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    for k, v in res.items():
        print(f"{k:18s}", " | ".join(f"{t}: xc {m.get('xcorr', '-')} pk {m['peaks']} H {m['entropy']:.2f} fl {m['flux']:.3f}" for t, m in v.items()))
    os.makedirs(a.shots, exist_ok=True)
    sheet(a.wav, ["hit", "explosion", "gunshot"], os.path.join(a.shots, "f1b_repeat_v2_v21.png"), seeds=(1, 2, 3))
    sheet(a.wav, ["casing_drop", "chime", "modal_casing", "modal_bell_bar", "modal_metal"], os.path.join(a.shots, "f1b_sparse_metal_v2_v21.png"))


if __name__ == "__main__":
    main()
