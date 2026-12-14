# Image statistics for the realism comparison (concept vs renders), CPU only:
#   python img_stats.py <img> [<img> ...]  -> JSON per image (center-cropped to 4:3, resized to 960x720)
# mean sRGB, luminance mean / std (global contrast), RMS local contrast (8 px), saturation mean,
# green-dominant pixel share, Colorfulness (Hasler-Suesstrunk), edge density (gradient > 0.08),
# high-frequency energy (Laplacian std), dark / clipped shares.
import json
import sys

import numpy as np
from PIL import Image, ImageFilter


def stats(path):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    tw = min(w, int(h * 4 / 3))
    th = int(tw * 3 / 4)
    im = im.crop(((w - tw) // 2, (h - th) // 2, (w - tw) // 2 + tw, (h - th) // 2 + th)).resize((960, 720), Image.BICUBIC)
    a = np.asarray(im).astype(np.float64) / 255.0
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
    mx, mn = a.max(-1), a.min(-1)
    sat = np.where(mx > 1e-3, (mx - mn) / np.maximum(mx, 1e-3), 0)
    rg, yb = r - g, 0.5 * (r + g) - b
    colorful = np.hypot(rg.std(), yb.std()) + 0.3 * np.hypot(rg.mean(), yb.mean())
    L = Image.fromarray((lum * 255).astype(np.uint8))
    blur = np.asarray(L.filter(ImageFilter.GaussianBlur(8))).astype(np.float64) / 255.0
    local = np.sqrt(np.asarray(Image.fromarray(((lum - blur) ** 2 * 255 * 50).clip(0, 255).astype(np.uint8))
                               .filter(ImageFilter.GaussianBlur(8))).astype(np.float64) / 255 / 50)
    gy, gx = np.gradient(lum)
    grad = np.hypot(gx, gy)
    lap = lum[1:-1, 1:-1] * 4 - lum[:-2, 1:-1] - lum[2:, 1:-1] - lum[1:-1, :-2] - lum[1:-1, 2:]
    return {"image": path.replace("\\", "/").split("prompt_to_scene/")[-1],
            "mean_srgb": [round(float(x), 3) for x in a.reshape(-1, 3).mean(0)],
            "lum_mean": round(float(lum.mean()), 3), "lum_std": round(float(lum.std()), 3),
            "local_contrast": round(float(local.mean()), 4), "saturation": round(float(sat.mean()), 3),
            "green_share": round(float(((g > r) & (g > b)).mean()), 3), "colorfulness": round(float(colorful), 3),
            "edge_density": round(float((grad > 0.08).mean()), 4), "hf_energy": round(float(lap.std()), 4),
            "dark_share": round(float((lum < 0.05).mean()), 3), "clip_share": round(float((mx > 0.98).mean()), 3)}


if __name__ == "__main__":
    print(json.dumps([stats(p) for p in sys.argv[1:]], indent=1))
