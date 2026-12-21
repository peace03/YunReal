# Item 219 (Phase F1): objective before / after metrics and spectrogram sheets for the WAVs that
# f1_measure.py measure wrote (out/wav: v1_<name>_s<seed>.wav, v2_<name>_s<seed>.wav, modal_<material>_<tag>.wav).
# Pure numpy + Pillow (no plotting library). Metrics per clip, averaged over the five seeds:
#   entropy      spectral entropy of the mean power spectrum, 0..1 (1 = flat / rich, 0 = single line)
#   bw_hz        effective bandwidth: frequency span holding the 5 %..95 % of spectral energy
#   peaks        prominent spectral peaks (local maxima within 30 dB of the strongest, 1/6 octave apart)
#   flux         mean positive spectral flux between STFT frames (how much the spectrum moves over time)
#   edt_s / t20_s  Schroeder backward-integrated energy decay: early decay time (0..-10 dB x6) and T20 (-5..-25 dB x3)
#   diversity_db mean pairwise log-spectral distance between seeds (dB RMS over 100 Hz..16 kHz bands)
#   xcorr        mean pairwise peak normalized cross-correlation of the waveforms between seeds (1 = identical repeats)
#   python -P docs/experiments/phase_f1/tools/f1_analyze.py [--wav <dir>] [--shots <dir>]
import argparse
import itertools
import json
import os
import re
import wave

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
F1 = os.path.dirname(HERE)
V1 = ["laser", "coin", "jump", "powerup", "explosion", "hit", "click", "beep", "alarm", "whoosh", "chime", "footstep", "wind", "rain", "impact"]
NFFT = 2048
HOP = 256


def read_wav(path):
    with wave.open(path, "rb") as w:
        n, ch, sr, sw = w.getnframes(), w.getnchannels(), w.getframerate(), w.getsampwidth()
        raw = w.readframes(n)
    assert sw == 2, path
    x = np.frombuffer(raw, dtype="<i2").astype(np.float64) / 32768.0
    return x.reshape(-1, ch).mean(axis=1), sr


def stft_power(x, n=NFFT, hop=HOP):
    if len(x) < n:
        x = np.pad(x, (0, n - len(x)))
    win = np.hanning(n)
    frames = 1 + (len(x) - n) // hop
    idx = np.arange(n)[None, :] + hop * np.arange(frames)[:, None]
    return np.abs(np.fft.rfft(x[idx] * win, axis=1)) ** 2


def clip_metrics(x, sr):
    p = stft_power(x)
    freqs = np.fft.rfftfreq(NFFT, 1.0 / sr)
    mean = p.mean(axis=0) + 1e-20
    prob = mean / mean.sum()
    entropy = float(-(prob * np.log(prob)).sum() / np.log(len(prob)))
    cum = np.cumsum(prob)
    bw = float(freqs[np.searchsorted(cum, 0.95)] - freqs[np.searchsorted(cum, 0.05)])
    db = 10 * np.log10(mean)
    top = db.max()
    cand = [i for i in range(2, len(db) - 2) if db[i] > top - 30 and db[i] == db[i - 2:i + 3].max() and freqs[i] > 40]
    peaks, last = 0, 0.0
    for i in sorted(cand, key=lambda i: freqs[i]):
        if last == 0.0 or freqs[i] > last * 2 ** (1 / 6):
            peaks, last = peaks + 1, freqs[i]
    norm = np.sqrt(p) / (np.sqrt(p).sum(axis=1, keepdims=True) + 1e-12)
    flux = float(np.clip(np.diff(norm, axis=0), 0, None).sum(axis=1).mean()) if len(norm) > 1 else 0.0
    e = x ** 2
    edc = np.cumsum(e[::-1])[::-1]
    edc_db = 10 * np.log10(edc / (edc[0] + 1e-30) + 1e-30)

    def t_at(level):
        i = np.argmax(edc_db <= level)
        return i / sr if edc_db[i] <= level else None

    t0, t5, t10, t25 = t_at(-0.01), t_at(-5), t_at(-10), t_at(-25)
    edt = (t10 - (t0 or 0.0)) * 6 if t10 is not None else None
    t20 = (t25 - t5) * 3 if (t25 is not None and t5 is not None) else None
    return {"entropy": entropy, "bw_hz": bw, "peaks": peaks, "flux": flux, "edt_s": edt, "t20_s": t20}, mean


def band_db(mean, sr):
    freqs = np.fft.rfftfreq(NFFT, 1.0 / sr)
    edges = 100 * 2 ** (np.arange(0, 22) / 3)  # 1/3 octave, 100 Hz .. ~16 kHz
    out = []
    for lo, hi in zip(edges[:-1], edges[1:]):
        m = (freqs >= lo) & (freqs < hi)
        out.append(10 * np.log10(mean[m].sum() + 1e-20))
    v = np.array(out)
    return np.maximum(v - v.max(), -60.0)  # bands more than 60 dB down count as -60 dB


def xcorr_peak(a, b):
    n = len(a) + len(b) - 1
    size = 1 << (n - 1).bit_length()
    c = np.fft.irfft(np.fft.rfft(a, size) * np.conj(np.fft.rfft(b, size)), size)
    return float(np.abs(c).max() / (np.sqrt((a ** 2).sum() * (b ** 2).sum()) + 1e-20))


def group_metrics(clips):
    rows, bands = [], []
    for x, sr in clips:
        m, mean = clip_metrics(x, sr)
        rows.append(m)
        bands.append(band_db(mean, sr))
    agg = {}
    for k in rows[0]:
        vals = [r[k] for r in rows if r[k] is not None]
        agg[k] = round(float(np.mean(vals)), 4) if vals else None
    pairs = list(itertools.combinations(range(len(clips)), 2))
    agg["diversity_db"] = round(float(np.mean([np.sqrt(np.mean((bands[i] - bands[j]) ** 2)) for i, j in pairs])), 3) if pairs else None
    agg["xcorr"] = round(float(np.mean([xcorr_peak(clips[i][0], clips[j][0]) for i, j in pairs])), 4) if pairs else None
    agg["seconds"] = round(float(np.mean([len(x) / sr for x, sr in clips])), 3)
    return agg


# ---- spectrogram images -------------------------------------------------------------------------
_CMAP = np.array([[0, 0, 4], [40, 11, 84], [101, 21, 110], [159, 42, 99], [212, 72, 66], [245, 125, 21], [250, 193, 39], [252, 255, 164]], float)


def colorize(v):
    v = np.clip(v, 0, 1) * (len(_CMAP) - 1)
    i = np.floor(v).astype(int)
    j = np.minimum(i + 1, len(_CMAP) - 1)
    t = (v - i)[..., None]
    return (_CMAP[i] * (1 - t) + _CMAP[j] * t).astype(np.uint8)


def spectrogram_img(x, sr, width=560, height=200, seconds=None, fmin=40.0, fmax=20000.0):
    p = stft_power(x, 1024, 128)
    freqs = np.fft.rfftfreq(1024, 1.0 / sr)
    db = 10 * np.log10(p + 1e-14)
    db = (db - (db.max() - 80)) / 80  # 80 dB range
    total = seconds or len(x) / sr
    cols = np.clip((np.arange(width) / width * total * sr / 128).astype(int), 0, len(db) - 1)
    valid = (np.arange(width) / width * total) <= len(x) / sr
    fy = fmin * (fmax / fmin) ** (1 - np.arange(height) / (height - 1))  # log frequency, top = fmax
    rows = np.clip(np.searchsorted(freqs, fy), 0, len(freqs) - 1)
    img = db[cols][:, rows].T
    img[:, ~valid] = 0
    return Image.fromarray(colorize(img))


def label(im, text, xy=(4, 2)):
    d = ImageDraw.Draw(im)
    d.rectangle([xy[0] - 2, xy[1] - 1, xy[0] + 7 * len(text), xy[1] + 11], fill=(0, 0, 0))
    d.text(xy, text, fill=(255, 255, 255))


def pair_sheet(names, load_a, load_b, title_a, title_b, path, width=420, height=150):
    pad = 18
    sheet = Image.new("RGB", (2 * width + 3 * 6, len(names) * (height + pad) + pad), (24, 24, 24))
    ImageDraw.Draw(sheet).text((6, 3), f"{title_a}  |  {title_b}   (log freq 40 Hz..20 kHz, 80 dB, shared time axis per row)", fill=(220, 220, 220))
    for r, name in enumerate(names):
        a, b = load_a(name), load_b(name)
        secs = max(len(c[0]) / c[1] for c in (a, b) if c is not None)
        y = pad + r * (height + pad)
        for c, (clip, tag) in enumerate(((a, title_a), (b, title_b))):
            x0 = 6 + c * (width + 6)
            if clip is None:
                ImageDraw.Draw(sheet).text((x0 + 4, y + height // 2), f"{name}: no {tag} recipe", fill=(160, 160, 160))
                continue
            im = spectrogram_img(clip[0], clip[1], width, height, secs)
            label(im, f"{tag} {name}  {len(clip[0]) / clip[1]:.2f}s")
            sheet.paste(im, (x0, y))
    sheet.save(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav", default=os.path.join(F1, "out", "wav"))
    ap.add_argument("--shots", default=os.path.join(F1, "shots"))
    ap.add_argument("--results", default=os.path.join(F1, "results"))
    a = ap.parse_args()
    os.makedirs(a.shots, exist_ok=True)
    groups = {}
    for fn in sorted(os.listdir(a.wav)):
        m = re.match(r"(v1|v2)_(.+)_s(\d+)\.wav$", fn)
        if m:
            groups.setdefault((m.group(1), m.group(2)), []).append(read_wav(os.path.join(a.wav, fn)))
    res = {"v1": {}, "v2": {}}
    for (ver, name), clips in sorted(groups.items()):
        res[ver][name] = group_metrics(clips)
    keys = ["entropy", "bw_hz", "peaks", "flux", "edt_s", "t20_s", "diversity_db", "xcorr", "seconds"]
    for ver in ("v1", "v2"):
        common = [n for n in V1 if n in res[ver]]
        res[f"{ver}_mean_15"] = {k: round(float(np.mean([res[ver][n][k] for n in common if res[ver][n][k] is not None])), 4) for k in keys}
    res["v2_mean_all"] = {k: round(float(np.mean([v[k] for v in res["v2"].values() if v[k] is not None])), 4) for k in keys}
    modal = {}
    for fn in sorted(os.listdir(a.wav)):
        m = re.match(r"modal_(.+)_(soft|hard|heavy|light)\.wav$", fn)
        if m:
            x, sr = read_wav(os.path.join(a.wav, fn))
            modal[f"{m.group(1)}/{m.group(2)}"] = {k: (round(v, 4) if isinstance(v, float) else v) for k, v in clip_metrics(x, sr)[0].items()}
    res["modal"] = modal
    os.makedirs(a.results, exist_ok=True)
    with open(os.path.join(a.results, "f1_metrics.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    print("v1 mean", res["v1_mean_15"])
    print("v2 mean", res["v2_mean_15"])

    def loader(ver, seed=1):
        def f(name):
            p = os.path.join(a.wav, f"{ver}_{name}_s{seed}.wav")
            return read_wav(p) if os.path.exists(p) else None
        return f

    pair_sheet(V1[:8], loader("v1"), loader("v2"), "v1", "v2", os.path.join(a.shots, "f1_spectrogram_v1_v2_a.png"))
    pair_sheet(V1[8:], loader("v1"), loader("v2"), "v1", "v2", os.path.join(a.shots, "f1_spectrogram_v1_v2_b.png"))
    new = sorted(n for (ver, n) in groups if ver == "v2" and n not in V1)
    pair_sheet(new, loader("v2", 1), loader("v2", 2), "v2 seed1", "v2 seed2", os.path.join(a.shots, "f1_spectrogram_v2_new.png"))
    mats = sorted({k.split("/")[0] for k in modal})

    def modal_loader(tag):
        def f(name):
            p = os.path.join(a.wav, f"modal_{name}_{tag}.wav")
            return read_wav(p) if os.path.exists(p) else None
        return f

    pair_sheet(mats, modal_loader("light"), modal_loader("heavy"), "modal light", "modal heavy", os.path.join(a.shots, "f1_spectrogram_modal.png"))
    fit = os.path.join(F1, "out", "fit")
    if os.path.isdir(fit):
        names = sorted({fn.rsplit("_", 1)[0] for fn in os.listdir(fit) if fn.endswith(".wav")})

        def fit_loader(kind):
            return lambda n: read_wav(os.path.join(fit, f"{n}_{kind}.wav"))

        pair_sheet(names, fit_loader("reference"), fit_loader("fitted"), "AbS reference (256 modes)", "fitted table",
                   os.path.join(a.shots, "f1_spectrogram_abs_fit.png"))
        rt = {}
        for n in names:
            (xr, sr), (xf, _) = fit_loader("reference")(n), fit_loader("fitted")(n)
            mr, pr = clip_metrics(xr, sr)
            mf, pf = clip_metrics(xf, sr)
            br, bf = band_db(pr, sr), band_db(pf, sr)
            top = br > -30.0  # bands within 30 dB of the reference's strongest band
            rt[n] = {"band_db_rms": round(float(np.sqrt(np.mean((br - bf) ** 2))), 3),
                     "band_db_rms_top30": round(float(np.sqrt(np.mean((br[top] - bf[top]) ** 2))), 3), "bands_top30": int(top.sum()),
                     "xcorr": round(xcorr_peak(xr, xf), 4),
                     "t20_ref_s": round(mr["t20_s"], 4) if mr["t20_s"] else None, "t20_fit_s": round(mf["t20_s"], 4) if mf["t20_s"] else None,
                     "edt_ref_s": round(mr["edt_s"], 4) if mr["edt_s"] else None, "edt_fit_s": round(mf["edt_s"], 4) if mf["edt_s"] else None}
        res["abs_roundtrip"] = rt
        with open(os.path.join(a.results, "f1_metrics.json"), "w", encoding="utf-8") as f:
            json.dump(res, f, indent=1)
        print("abs", rt)
    print("shots in", a.shots)


if __name__ == "__main__":
    main()
