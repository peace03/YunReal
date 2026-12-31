"""Clay and normal picture of the reconstruction for every square of crops.json (shape only: no skin, no hair).

usage: python -I shape_views.py <refined .npz> <crops.json> <out folder> [pixels]
Writes <view>_clay.png and <view>_normal.png. Outputs are local data.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import clay  # noqa: E402


def main(refined, crops, out, pixels="1080"):
    d = np.load(refined)
    os.makedirs(out, exist_ok=True)
    names, size = [str(n) for n in d["names"]], int(pixels)
    for view, (source, box) in json.load(open(crops, encoding="utf-8")).items():
        if view.endswith("_soft"):
            continue
        a, n, _ = clay.shade(d["x"], d["tris"], d["cams"][names.index(source)], box, size, size, d["eyes"])
        for kind, picture in (("clay", a), ("normal", n)):
            Image.fromarray((picture * 255).astype("u1")).save(f"{out}/{view}_{kind}.png")


if __name__ == "__main__":
    main(*sys.argv[1:])
