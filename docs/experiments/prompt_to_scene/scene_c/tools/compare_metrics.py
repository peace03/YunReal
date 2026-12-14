# Quantitative realism proxies against the concept photo (numpy + Pillow only).
#   python -P tools/compare_metrics.py concept.jpg shot_a.png shot_c.png ...
# All images are resized to 960x720 (concept aspect, centre crop). Metrics:
#   flat_frac   share of 8x8 blocks with almost no luminance detail (std < 2/255): flat-shaded CG areas
#   hf_energy   mean |Laplacian| of luminance (fine detail, photos are high)
#   grad_kl     KL divergence of the gradient-magnitude histogram vs the concept (lower = closer)
#   color_emd   mean 1-D earth mover's distance of the a*/b*-like opponent channels vs the concept
#   lum_emd     EMD of luminance vs the concept
# They are proxies only: a high-detail CG frame can still look fake. Read with the checklist score.
import json
import sys

import numpy as np
from PIL import Image

W, H = 960, 720


def load(path):
    im = Image.open(path).convert("RGB")
    r = W / H
    if im.width / im.height > r:
        w = int(im.height * r)
        im = im.crop(((im.width - w) // 2, 0, (im.width - w) // 2 + w, im.height))
    else:
        h = int(im.width / r)
        im = im.crop((0, (im.height - h) // 2, im.width, (im.height - h) // 2 + h))
    return np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255.0


def stats(a):
    y = 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]
    blocks = y[: H // 8 * 8, : W // 8 * 8].reshape(H // 8, 8, W // 8, 8).std(axis=(1, 3))
    lap = np.abs(4 * y[1:-1, 1:-1] - y[:-2, 1:-1] - y[2:, 1:-1] - y[1:-1, :-2] - y[1:-1, 2:])
    gy, gx = np.gradient(y)
    g = np.hypot(gx, gy)
    o1 = a[..., 0] - a[..., 1]
    o2 = 0.5 * (a[..., 0] + a[..., 1]) - a[..., 2]
    return {"y": y, "flat": float((blocks < 2 / 255).mean()), "hf": float(lap.mean()), "g": g, "o1": o1, "o2": o2}


def emd(a, b):
    qa = np.quantile(a.ravel(), np.linspace(0, 1, 201))
    qb = np.quantile(b.ravel(), np.linspace(0, 1, 201))
    return float(np.abs(qa - qb).mean())


def kl(a, b):
    bins = np.linspace(0, 0.3, 61)
    pa = np.histogram(np.clip(a, 0, 0.3), bins)[0] + 1.0
    pb = np.histogram(np.clip(b, 0, 0.3), bins)[0] + 1.0
    pa, pb = pa / pa.sum(), pb / pb.sum()
    return float(np.sum(pb * np.log(pb / pa)))


def main():
    ref = stats(load(sys.argv[1]))
    rows = []
    for p in sys.argv[1:]:
        s = stats(load(p))
        rows.append({"image": p.replace("\\", "/").split("/")[-1], "flat_frac": round(s["flat"], 3),
                     "hf_energy": round(s["hf"], 4), "grad_kl": round(kl(ref["g"], s["g"]), 3),
                     "color_emd": round((emd(ref["o1"], s["o1"]) + emd(ref["o2"], s["o2"])) / 2, 4),
                     "lum_emd": round(emd(ref["y"], s["y"]), 4)})
    print(json.dumps(rows, indent=1))


if __name__ == "__main__":
    main()
