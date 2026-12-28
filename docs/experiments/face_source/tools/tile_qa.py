"""Automatic check of a face render in native-pixel tiles (no resizing). python -I tile_qa.py <old.png> <new.png> <out.jpg> <out.json>
Both images: same camera, size, samples and grain. Skin tiles are found by colour; the old head is the known-waxy reference."""
import json, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter as gf

A, B, SHEET, OUT = sys.argv[1:5]; T = 160; load = lambda p: np.asarray(Image.open(p).convert("RGB"), "f4") / 255
ims = [load(A), load(B)]; assert ims[0].shape == ims[1].shape
Y = lambda a: a @ np.array([0.2126, 0.7152, 0.0722], "f4")


def measure(a):
    y = Y(a); band = gf(y, 1.0) - gf(y, 5.0); rg = a[..., 0] - a[..., 1]; rg = gf(rg, 4) - gf(rg, 22)  # patches of blood, not the broad fall-off of the light
    skin = (a[..., 0] > a[..., 1] + 0.03) & (a[..., 1] > a[..., 2] - 0.02) & (gf(y, 6) > 0.35); s = np.stack([gf(a[..., k], 1.0) for k in range(3)], -1); blue = ((s[..., 0] - s[..., 2]) / s.mean(-1) < 0.16) & (s.mean(-1) > 0.3)  # washed out: the old lips have hundreds
    return y, band, rg, skin, blue


M = [measure(a) for a in ims]; h, w = M[0][0].shape; rows = []
for ty in range(0, h - T + 1, T):
    for tx in range(0, w - T + 1, T):
        s = np.s_[ty:ty + T, tx:tx + T]
        if min(m[3][s].mean() for m in M) < 0.97: continue
        rows.append([tx, ty] + [float(q) for y, band, rg, _, _ in M for q in (100 * band[s].std() / y[s].mean(), 100 * rg[s].std(), (y[s] > 0.98).mean())])
R = np.array(rows); med = lambda i: float(np.median(R[:, i]))
c = np.s_[int(h * 0.635):int(h * 0.72), int(w * 0.37):int(w * 0.63)]  # the mouth
blue = [int(m[4][c].sum()) for m in M]
res = {"tile_px": T, "skin_tiles": len(R), "relief_contrast_pct": [med(2), med(5)], "blood_variation": [med(3), med(6)], "tiles_with_more_relief": float((R[:, 5] > R[:, 2]).mean()), "washed_out_pixels_mouth": blue, "clipped": [float(R[:, 4].max()), float(R[:, 7].max())]}
res["checks"] = {"relief_up_25pct": res["relief_contrast_pct"][1] > 1.25 * res["relief_contrast_pct"][0], "blood_up_25pct": res["blood_variation"][1] > 1.25 * res["blood_variation"][0], "detector_sees_old_fault": blue[0] > 100, "mouth_not_blue": blue[1] < 0.5 * blue[0], "no_clipping": res["clipped"][1] < 0.01, "enough_tiles": len(R) >= 12}
res["pass"] = all(res["checks"].values()); json.dump(res, open(OUT, "w"), indent=1); print(json.dumps(res, indent=1))
F = ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", 17); C = 400
spots = [("눈·속눈썹", 0.33, 0.35), ("볼", 0.27, 0.48), ("코·콧방울", 0.54, 0.52), ("입·입가", 0.40, 0.66), ("턱선", 0.68, 0.75), ("이마·앞머리", 0.38, 0.14)]
S = Image.new("RGB", (C * len(spots), 2 * (C + 26)), (18, 19, 22)); d = ImageDraw.Draw(S)
for r, a in enumerate(ims):
    for k, (n, cx, cy) in enumerate(spots):
        x, y = (int(np.clip(q * L - C / 2, 0, L - C)) for q, L in ((cx, w), (cy, h))); S.paste(Image.fromarray((a[y:y + C, x:x + C] * 255).astype("u1")), (k * C, r * (C + 26) + 26)); d.text((k * C + 6, r * (C + 26) + 2), ("이전 A · " if r == 0 else "새 A · ") + n + " · 1:1", font=F, fill=(230, 230, 230))
S.save(SHEET, quality=92)
