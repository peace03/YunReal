# Item 191: compose before/after JPG shots from closeup.py captures.
#   python -P make_shots.py ab   <base_cap_dir> <new_cap_dir> <view> <out.jpg> [aov]   full frame + 3x crop of the most changed area
#   python -P make_shots.py seq  <cap_dir> <view> <out.jpg> [n]                         consecutive wind frames (seq_0..n-1)
#   python -P make_shots.py grid <out.jpg> <label=png> ...                               labelled 2-column grid
# `ab` prints a JSON line of the luminance diff (changed / brighter / darker pixels, mean dL) for results/.
import json
import sys

import numpy as np
from PIL import Image, ImageDraw

LUMA = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)


def load(path):
    return Image.open(path).convert("RGB")


def label(img, text):
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, 8 + 7 * len(text), 18), fill=(0, 0, 0))
    d.text((4, 3), text, fill=(255, 255, 255))
    return img


def most_changed(a, b, h, w):
    # Brightened area (the removed dark fringe / recovered thin parts), not TAA noise moving both ways.
    d = np.maximum(((b - a) @ LUMA) - 2 / 255, 0)
    s = np.pad(np.cumsum(np.cumsum(d, 0), 1), ((1, 0), (1, 0)))
    H, W = d.shape
    best = (-1.0, 0, 0)
    for y in range(0, H - h, 15):
        for x in range(0, W - w, 15):
            v = s[y + h, x + w] - s[y, x + w] - s[y + h, x] + s[y, x]
            if v > best[0]:
                best = (v, x, y)
    return best[1], best[2]


def ab(base_dir, new_dir, view, out, aov="lit"):
    ia, ib = load(f"{base_dir}/{view}/{aov}.png"), load(f"{new_dir}/{view}/{aov}.png")
    a = np.asarray(ia, dtype=np.float32) / 255
    b = np.asarray(ib, dtype=np.float32) / 255
    d = (b - a) @ LUMA
    m = np.abs(d) > 2 / 255
    W, H = ia.size
    cw, ch = W // 6, H // 6
    x, y = most_changed(a, b, ch, cw)
    if aov == "albedo":  # dark forest albedo: x2.2 for display only (stats above use the raw values)
        ia = Image.fromarray(np.clip(a * 2.2 * 255, 0, 255).astype(np.uint8))
        ib = Image.fromarray(np.clip(b * 2.2 * 255, 0, 255).astype(np.uint8))
    half = (W // 2, H // 2)
    top = Image.new("RGB", (W, H // 2))
    top.paste(label(ia.resize(half, Image.LANCZOS), f"before {view}"), (0, 0))
    top.paste(label(ib.resize(half, Image.LANCZOS), f"after {view}"), (W // 2, 0))
    ImageDraw.Draw(top).rectangle((x // 2, y // 2, (x + cw) // 2, (y + ch) // 2), outline=(255, 60, 60))
    ImageDraw.Draw(top).rectangle((W // 2 + x // 2, y // 2, W // 2 + (x + cw) // 2, (y + ch) // 2), outline=(255, 60, 60))
    crop = (x, y, x + cw, y + ch)
    zs = (W // 2, int(W // 2 * ch / cw))
    bot = Image.new("RGB", (W, zs[1]))
    bot.paste(label(ia.crop(crop).resize(zs, Image.NEAREST), "before 3x"), (0, 0))
    bot.paste(label(ib.crop(crop).resize(zs, Image.NEAREST), "after 3x"), (W // 2, 0))
    o = Image.new("RGB", (W, top.height + bot.height))
    o.paste(top, (0, 0))
    o.paste(bot, (0, top.height))
    o.save(out, quality=88)
    stats = {
        "view": view, "aov": aov, "changed_px": int(m.sum()), "brighter_px": int((d > 2 / 255).sum()),
        "darker_px": int((d < -2 / 255).sum()), "mean_dL_changed": round(float(d[m].mean()) if m.any() else 0.0, 4),
        "crop": [x, y, cw, ch],
    }
    print(json.dumps(stats))


def seq(cap_dir, view, out, n=4):
    frames = [load(f"{cap_dir}/{view}/seq_{i}/lit.png") for i in range(int(n))]
    W, H = frames[0].size
    cw, ch = W // 2, H // 2
    x0, y0 = (W - cw) // 2, (H - ch) // 2
    tiles = [label(f.crop((x0, y0, x0 + cw, y0 + ch)), f"{view} t+{2 * i} frames") for i, f in enumerate(frames)]
    cols = 2
    rows = (len(tiles) + cols - 1) // cols
    o = Image.new("RGB", (cw * cols, ch * rows))
    for i, t in enumerate(tiles):
        o.paste(t, ((i % cols) * cw, (i // cols) * ch))
    o.save(out, quality=88)


def grid(out, *items):
    imgs = [(k, load(v)) for k, v in (it.split("=", 1) for it in items)]
    W, H = imgs[0][1].size
    tw, th = W // 2, H // 2
    rows = (len(imgs) + 1) // 2
    o = Image.new("RGB", (W, th * rows))
    for i, (k, im) in enumerate(imgs):
        o.paste(label(im.resize((tw, th), Image.LANCZOS), k), ((i % 2) * tw, (i // 2) * th))
    o.save(out, quality=88)


if __name__ == "__main__":
    {"ab": ab, "seq": seq, "grid": grid}[sys.argv[1]](*sys.argv[2:])
