"""Fetches the three "Soft Porcelain v1" skin maps (MIT, Copyright (c) 2026 Avetis Zakharyan and Humanoit
contributors) and bakes the small seamless tiles the engine ships. Nothing else of the upstream project is
read: no reference photo, character model or rig.

  python -P packs/skin/tools/porcelain_tiles.py --out samples/skyline42/skin/soft_porcelain_v1     needs numpy + Pillow

Changes to the maps: opposite edges are blended over 144 px so they tile, the colour keeps only its
deviation from the mean at half the low-frequency contrast, everything is resampled to 1024 px and re-encoded."""
import argparse
import hashlib
import os
import sys
import urllib.request

import numpy as np
from PIL import Image

COMMIT = "31ebd492d41543327421d4ff33850549b15a675b"  # LICENSES.md and services/pack-files.json with these hashes
MAPS = {"color": ("9df2e63700578f3958c7c03f9a23b15d7ff3a04b5f088fba14e29c74a37982f0", 4854499),
        "gray": ("2553a1abd1d780f47e6e4707ca475ebf57e49d10a3aa24c47c1601c3f585e3e0", 4654997),
        "normal": ("f7da09b9c5ec1138fa85721e0c07f57fbebf02ccdf74b8b4b79fceb0bd707be9", 7417927)}
OVERLAP, SIZE = 144, 1024


def cache_dir():
    root = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "models")
    return os.path.join(root, "soft_porcelain_v1")


def fetch(name):
    sha, size = MAPS[name]
    path = os.path.join(cache_dir(), name + ".png")
    if not os.path.isfile(path):
        os.makedirs(cache_dir(), exist_ok=True)
        req = urllib.request.Request("https://humanoit.dev/library/" + sha, headers={"User-Agent": "asset-fetch/1.0"})
        with urllib.request.urlopen(req, timeout=120) as r:
            data = r.read(size + 1)
        with open(path + ".part", "wb") as f:
            f.write(data)
        os.replace(path + ".part", path)
    with open(path, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != sha:
            sys.exit(f"{path}: SHA-256 differs from the pinned upstream file")
    return np.asarray(Image.open(path).convert("RGB"), np.float32) / 255


def tileable(a):
    """Cross-fades the last OVERLAP rows / columns into the first ones."""
    t = 0.5 - 0.5 * np.cos(np.pi * np.arange(OVERLAP) / OVERLAP)
    for axis in (0, 1):
        a = np.moveaxis(a, axis, 0)
        w = t[:, None, None]
        a = np.concatenate([a[:OVERLAP] * w + a[-OVERLAP:] * (1 - w), a[OVERLAP:-OVERLAP]])
        a = np.moveaxis(a, 0, axis)
    return a


def resize(a):
    """Box-like periodic resample: pad by wrapping so the filter sees the other side."""
    n, pad = a.shape[0], 32
    p = np.pad(a, ((pad, pad), (pad, pad), (0, 0)), mode="wrap")
    out = SIZE + round(2 * pad * SIZE / n)
    k = (out - SIZE) // 2
    ch = [np.asarray(Image.fromarray(p[..., c]).resize((out, out), Image.LANCZOS))[k:k + SIZE, k:k + SIZE] for c in range(3)]
    return np.stack(ch, -1)


def lowpass(a, cells=12):
    f = np.fft.rfft2(a, axes=(0, 1))
    fy, fx = np.fft.fftfreq(a.shape[0])[:, None] * a.shape[0], np.fft.rfftfreq(a.shape[1])[None] * a.shape[1]
    return np.fft.irfft2(f * np.exp(-(fx ** 2 + fy ** 2) / (2 * cells ** 2))[..., None], s=a.shape[:2], axes=(0, 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    color, gray, normal = (resize(tileable(fetch(n))) for n in ("color", "gray", "normal"))
    low = lowpass(color)
    color = color - 0.5 * (low - low.mean((0, 1)))
    gray = gray - 0.6 * (lowpass(gray) - gray.mean((0, 1)))
    mean = normal[..., :2].mean((0, 1))
    normal[..., :2] -= mean - 0.5
    for name, img, q in (("color", color, 90), ("gray", gray, 90), ("normal", normal, 95)):
        im = Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8))
        (im.convert("L").convert("RGB") if name == "gray" else im).save(os.path.join(a.out, name + ".jpg"), quality=q, subsampling=0)
        print(name, "mean", np.round(img.mean((0, 1)), 4), "std", np.round(img.std((0, 1)), 4))


if __name__ == "__main__":
    main()
