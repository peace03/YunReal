"""Cuts a three-panel portrait sheet (left profile, front, right profile) and cuts the front head out for generate.py.

usage: python -I panels.py split <sheet.png> <x0,x1,x2,x3> <out folder>
       python -I panels.py registered <sheet.png> <refined .npz> <out folder>
       python -I panels.py cutout <picture.png> <view .npz of mv_recon/view_inputs.py> <lowest row> <out.png>
`split` writes left.png, front.png, right.png and views.json for the tools in mv_recon. `cutout` uses the matte of the view file and ends
the head at a row just under the neck: the cube the generator fills is then used for the head and not for the shirt.
Portraits are local data and are never committed.
"""
import json
import os
import sys

import numpy as np
from PIL import Image


def split(sheet, cuts, out):
    os.makedirs(out, exist_ok=True)
    a = Image.open(sheet).convert("RGB")
    x = [int(v) for v in cuts.split(",")]
    views = []
    for i, (name, weight) in enumerate((("left", 1.0), ("front", 1.5), ("right", 1.0))):
        path = f"{out}/{name}.png".replace("\\", "/")
        a.crop((x[i], 0, x[i + 1], a.height)).save(path)
        views.append({"name": name, "image": path, "weight": weight})
    json.dump({"views": [views[1], views[0], views[2]]}, open(f"{out}/views.json", "w"), indent=1)


def registered(sheet, refined, out):
    """Use the registration's panel sizes in physical left/front/right order."""
    with np.load(refined) as head:
        sizes = dict(zip(head["names"].astype(str), head["sizes"], strict=True))
    panels = np.asarray([sizes[name] for name in ("left", "front", "right")], dtype=int)
    cuts = np.r_[0, panels[:, 0].cumsum()]
    with Image.open(sheet) as image:
        if cuts[-1] != image.width or not np.all(panels[:, 1] == image.height):
            raise ValueError("the input sheet dimensions do not match the registered panels")
    split(sheet, ",".join(str(x) for x in cuts), out)


def cutout(picture, view, lowest, out):
    a, m = np.asarray(Image.open(picture).convert("RGB")), np.load(view)["matte"].astype("f4").copy()
    m[int(lowest):] = 0
    Image.fromarray(np.dstack([a, (np.clip(m * 1.04 - 0.02, 0, 1) * 255).round().astype("u1")])).save(out)


if __name__ == "__main__":
    {"split": split, "registered": registered, "cutout": cutout}[sys.argv[1]](*sys.argv[2:])
