# Pixel comparison of two capture folders: count of differing pixels, max and mean abs difference (8-bit), PSNR.
#   python -P g4c_diff.py <dirA> <dirB> [name ...]
import os
import sys

import numpy as np
from PIL import Image

a, b = sys.argv[1:3]
names = sys.argv[3:] or sorted(f[:-4] for f in os.listdir(a) if f.endswith(".png") and os.path.exists(os.path.join(b, f)))
bad = 0
for n in names:
    x, y = (np.asarray(Image.open(os.path.join(d, n + ".png")).convert("RGB")).astype(np.int16) for d in (a, b))
    if x.shape != y.shape:
        print(f"{n:30s} size {x.shape} != {y.shape}")
        bad = 1
        continue
    d = np.abs(x - y)
    px = int(np.count_nonzero(d.max(axis=2)))
    mse = float((d.astype(np.float64) ** 2).mean())
    bad |= px != 0
    print(f"{n:30s} diff_px={px} max={d.max()} mean={d.mean():.4f} psnr={'inf' if mse == 0 else round(10 * np.log10(65025 / mse), 2)}")
sys.exit(bad)
