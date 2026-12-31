"""Lists the GPU resources of a recording that pack_data.py and pack_hair.py read back. usage: readable.py <capture dir> <out json>"""
import json
import sys

BYTES = dict(r32uint=4, r32float=4, rgba8unorm=4, bgra8unorm=4, rgba8uint=4, r8unorm=1, rg8unorm=2, r16float=2, rg16float=4, r16uint=2, rg16uint=4,
             rgba16float=8, rgba16uint=8, rgba16unorm=8, rg32float=8, rg32uint=8, rgba32float=16, rgba32uint=16, rg16snorm=4, rgba8snorm=4)
BYTES["rgba8unorm-srgb"] = 4
out = []
with open(sys.argv[1] + "/meta.json", encoding="utf-8") as file:
    objects = json.load(file)
for number, kind, desc, dead in objects:
    if dead or kind not in ("buffer", "texture"):
        continue
    if kind == "buffer":
        size = desc["size"]
    else:
        w, h, layers = (desc["size"] + [1, 1])[:3]
        size = w * h * layers * BYTES.get(desc["format"], 0)
        if w in (1920, 960):  # screen targets
            continue
    if 16 <= size <= 34_000_000:
        out.append([number, 0])
with open(sys.argv[2], "w") as file:
    json.dump(out, file)
