"""Portrait beside render for every view of make_views.py.

usage: compare_sheet.py <crops.json> <renders dir> <out.png> <view>=<portrait.png>... [--views a,b] [--cell 720] [--columns 2]
The sheet shows the input portrait, so it stays out of the repository.
"""

import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont

LABELS = {
    "front": "정면", "deg45": "45도", "side": "측면", "eye_1to1": "눈 1:1", "skin_1to1": "피부 1:1",
    "lips_1to1": "입술 1:1", "hair_1to1": "헤어 1:1", "ear_1to1": "귀 1:1",
}


def option(args, name, fallback):
    if name not in args:
        return fallback
    at = args.index(name)
    value = args[at + 1]
    del args[at:at + 2]
    return value


def main(args):
    views = option(args, "--views", "")
    cell = int(option(args, "--cell", "720"))
    columns = int(option(args, "--columns", "2"))
    with open(args[0], encoding="utf8") as file:
        crops = json.load(file)
    renders, out = args[1], args[2]
    portraits = {name: Image.open(path).convert("RGB") for name, path in (a.split("=", 1) for a in args[3:])}
    names = views.split(",") if views else list(crops)
    font = ImageFont.truetype(os.path.join(os.environ["WINDIR"], "Fonts", "malgun.ttf"), 22)
    bar = 34
    rows = -(-len(names) // columns)
    sheet = Image.new("RGB", (columns * (2 * cell + 12), rows * (cell + bar + 8)), (18, 18, 18))
    draw = ImageDraw.Draw(sheet)
    for i, name in enumerate(names):
        source, (x0, y0, x1, y1) = crops[name]
        left, top = (i % columns) * (2 * cell + 12), (i // columns) * (cell + bar + 8)
        w, h = portraits[source].size
        portrait = portraits[source].crop([round(v) for v in (x0 * w, y0 * h, x1 * w, y1 * h)])
        render = Image.open(os.path.join(renders, name + ".png")).convert("RGB")
        edge = (render.width - render.height) // 2
        render = render.crop((edge, 0, edge + render.height, render.height))
        for k, (image, title) in enumerate(((portrait, "입력 가상 초상"), (render, "YunReal 실험 3 실시간"))):
            sheet.paste(image.resize((cell, cell), Image.LANCZOS), (left + k * (cell + 4), top + bar))
            draw.text((left + k * (cell + 4) + 8, top + 3), f"{LABELS.get(name.removesuffix('_soft'), name)} · {title}", font=font, fill=(235, 235, 235))
    sheet.save(out)


if __name__ == "__main__":
    main(sys.argv[1:])
