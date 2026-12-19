# Item 181: pixel diff of the path D d12 captures (base = origin/main player, new = this item).
#   python -P docs/experiments/phase_b3/tools/bit_identity.py
import json
import os

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
B3 = os.path.abspath(os.path.join(HERE, ".."))
CAP = os.path.join(B3, "out", "cap")
PAIRS = [
    ("base vs new, no Weather", "base_none", "none"),
    ("base + empty entity patch vs new + empty entity patch", "base_patch_empty", "new_patch_empty"),
    ("base + empty entity patch vs new + clear Weather patch", "base_patch_empty", "clear_component"),
]


def diff(a, b):
    x = np.asarray(Image.open(a).convert("RGBA"), dtype=np.int16)
    y = np.asarray(Image.open(b).convert("RGBA"), dtype=np.int16)
    d = np.abs(x - y)
    return {"max": int(d.max()), "sum": int(d.sum()), "pixels_differing": int((d.max(axis=2) > 0).sum())}


out = []
for label, a, b in PAIRS:
    for cam in ("player", "review_cam"):
        r = diff(os.path.join(CAP, a, cam, "lit.png"), os.path.join(CAP, b, cam, "lit.png"))
        out.append({"pair": label, "camera": cam, **r})
        print(label, cam, r)
with open(os.path.join(B3, "results", "bit_identity.json"), "w", encoding="utf-8") as f:
    json.dump({"scene": "forest_cabin_d12, 1920x1080, render.capture_aov lit, 48 frames", "results": out}, f, indent=1)
