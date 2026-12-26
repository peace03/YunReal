#!/usr/bin/env python3
"""Labelled contact sheet (3x2 or 4x2, at most 8 frames) so a set of captures is reviewed in one image.

  python -P scripts/contact_sheet.py --report <gate.json | review_report.json> [--out sheet.jpg]
  python -P scripts/contact_sheet.py a.png b.png ... --out sheet.jpg      # labels = file names
  python -P scripts/contact_sheet.py frame.png --tile-crop --out crops.png   # 1:1 centre + quadrants
  python -P scripts/contact_sheet.py frame.png --tile-crop --region 900,400 --region 0,0,800,200
  python -P scripts/contact_sheet.py --self-test
--tile-crop never resizes: every tile is the frame's own pixels (640x360 unless --region gives a size).
Idea (labelled frame sheets for review) after nano-code2video in NVlabs/nanolize (Apache-2.0); 1:1 crop
review after Prithvi-Web/cinematic-city-blender (MIT); own code.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
MAX_FRAMES, SHEET_W, BAR = 8, 1920, 26
TILE_W, TILE_H = 640, 360


def pick(items):
    """At most 8, evenly spaced, first and last kept."""
    n = len(items)
    return items if n <= MAX_FRAMES else [items[round(i * (n - 1) / (MAX_FRAMES - 1))] for i in range(MAX_FRAMES)]


def sheet(items, out, cols=0):
    """items: [(image path, label)]. Writes `out`, returns (cols, rows)."""
    if not items:
        raise ValueError("no frames for a contact sheet")
    items = pick(items)
    cols = cols or (3 if len(items) <= 6 else 4)
    rows = (len(items) + cols - 1) // cols
    with Image.open(items[0][0]) as first:
        w = SHEET_W // cols
        h = round(w * first.height / first.width)
    img = Image.new("RGB", (w * cols, (h + BAR) * rows), (20, 20, 20))
    d = ImageDraw.Draw(img)
    font = ImageFont.load_default(18)  # labels are ids and times (ASCII)
    for i, (path, label) in enumerate(items):
        x, y = i % cols * w, i // cols * (h + BAR)
        with Image.open(path) as src:
            img.paste(src.convert("RGB").resize((w, h)), (x, y + BAR))
        d.text((x + 6, y + 3), label, fill=(235, 235, 235), font=font)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    img.save(out, quality=90)
    return cols, rows


def tile_boxes(size, regions=()):
    """[(label, (x, y, w, h))] inside a frame of `size`. regions: (x, y[, w, h]), top-left corner;
    none = the centre and the middle of each quadrant. Boxes are shifted (and cut) to stay inside."""
    fw, fh = size

    def box(x, y, w, h):
        if w <= 0 or h <= 0:
            raise ValueError("a region needs a positive width and height")
        w, h = min(w, fw), min(h, fh)
        return min(max(x, 0), fw - w), min(max(y, 0), fh - h), w, h

    if regions:
        out = [(f"#{i + 1}", box(*r, *((TILE_W, TILE_H) if len(r) == 2 else ()))) for i, r in enumerate(regions)]
    else:
        points = (("top-left", 1, 1), ("top-right", 3, 1), ("center", 2, 2),
                  ("bottom-left", 1, 3), ("bottom-right", 3, 3))
        out = [(name, box(fw * px // 4 - TILE_W // 2, fh * py // 4 - TILE_H // 2, TILE_W, TILE_H))
               for name, px, py in points]
    return [(f"{name}  x={x} y={y} {w}x{h}", (x, y, w, h)) for name, (x, y, w, h) in out]


def tile_sheet(path, out, regions=()):
    """1:1 crops of one frame, labelled, at most 3 per row. Writes `out`, returns (cols, rows)."""
    with Image.open(path) as src:
        frame = src.convert("RGB")
    boxes = tile_boxes(frame.size, regions)
    cw, ch = max(b[2] for _, b in boxes), max(b[3] for _, b in boxes)
    cols = min(len(boxes), 3)
    rows = (len(boxes) + cols - 1) // cols
    img = Image.new("RGB", (cw * cols, (ch + BAR) * rows), (20, 20, 20))
    d = ImageDraw.Draw(img)
    font = ImageFont.load_default(18)
    for i, (label, (x, y, w, h)) in enumerate(boxes):
        ox, oy = i % cols * cw, i // cols * (ch + BAR)
        img.paste(frame.crop((x, y, x + w, y + h)), (ox, oy + BAR))
        d.text((ox + 6, oy + 3), label, fill=(235, 235, 235), font=font)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    img.save(out, quality=95, subsampling=0)  # PNG ignores these; JPEG keeps fine detail
    return cols, rows


def parse_region(text):
    values = tuple(int(v) for v in text.split(","))
    if len(values) not in (2, 4):
        raise argparse.ArgumentTypeError("--region is X,Y or X,Y,W,H")
    return values


def from_report(report):
    """(path, label) list from a quality_gate, long_qa or render.capture_review_pack report."""
    def abspath(p):
        return p if os.path.isabs(p) else os.path.join(REPO, p)

    if "views" in report:  # review_report.json
        return [(abspath(v["analyzed_path"]), v["name"]) for v in report["views"] if v.get("analyzed_path")]
    if "categories" in report:  # quality_gate.py
        caps = report["categories"]["exposure"]["metrics"].get("captures", [])
        return [(abspath(c["capture"]), c["camera"]) for c in caps]
    caps = [m for m in report["metrics"] if "capture" in m]  # long_qa: keep first and last time when too many
    if len(caps) > MAX_FRAMES:
        ends = {caps[0]["tag"], caps[-1]["tag"]}
        caps = [m for m in caps if m["tag"] in ends]
    return [(abspath(m["capture"]), f"{m['camera']}  {m['tag']} t={m['t']}s") for m in caps]


def self_test():
    assert pick(list(range(20))) == [0, 3, 5, 8, 11, 14, 16, 19]
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "f.png")
        Image.new("RGB", (320, 180), (200, 0, 0)).save(src)
        out = os.path.join(tmp, "sheet.png")
        for n, grid in ((6, (3, 2)), (8, (4, 2)), (12, (4, 2))):
            assert sheet([(src, f"shot{i}") for i in range(n)], out) == grid
            with Image.open(out) as im:
                assert im.width == SHEET_W and im.getpixel((5, BAR + 5)) == (200, 0, 0)
        frame = os.path.join(tmp, "frame.png")
        big = Image.effect_noise((1920, 1080), 64).convert("RGB")
        big.save(frame)
        assert tile_sheet(frame, out) == (3, 2)
        with Image.open(out) as im:
            assert im.size == (TILE_W * 3, (TILE_H + BAR) * 2)
            # 3rd tile = centre: exactly the frame's pixels, no resampling
            assert im.crop((TILE_W * 2, BAR, TILE_W * 3, BAR + TILE_H)).tobytes() == big.crop((640, 360, 1280, 720)).tobytes()
        assert [b for _, b in tile_boxes((1920, 1080), [(1900, -5), (0, 0, 4000, 10)])] == [
            (1280, 0, 640, 360), (0, 0, 1920, 10)]
        assert tile_sheet(frame, out, [(10, 20, 100, 50)]) == (1, 1)
        with Image.open(out) as im:
            assert im.crop((0, BAR, 100, BAR + 50)).tobytes() == big.crop((10, 20, 110, 70)).tobytes()
    long_qa = {"metrics": [{"capture": "a", "camera": c, "tag": f"t{t}", "t": t} for t in (0, 30, 60) for c in "ABCD"]}
    assert [label.split()[1] for _, label in from_report(long_qa)] == ["t0"] * 4 + ["t60"] * 4
    assert from_report({"views": [{"name": "hero", "analyzed_path": "x.png"}]})[0][1] == "hero"
    print("contact_sheet self-test OK")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("images", nargs="*")
    ap.add_argument("--report")
    ap.add_argument("--out")
    ap.add_argument("--cols", type=int, default=0, choices=(0, 3, 4))
    ap.add_argument("--tile-crop", action="store_true", help="1:1 crops of one frame")
    ap.add_argument("--region", action="append", type=parse_region, default=[], metavar="X,Y[,W,H]")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    if a.region and not a.tile_crop:
        ap.error("--region needs --tile-crop")
    if a.tile_crop and (a.report or len(a.images) != 1):
        ap.error("--tile-crop takes exactly one image")
    try:
        if a.tile_crop:
            out = a.out or os.path.splitext(a.images[0])[0] + "_tiles.png"
            cols, rows = tile_sheet(a.images[0], out, a.region)
            print(f"{os.path.abspath(out)} ({cols}x{rows})")
            return 0
        if a.report:
            with open(a.report, encoding="utf-8") as f:
                items = from_report(json.load(f))
        else:
            items = [(p, os.path.splitext(os.path.basename(p))[0]) for p in a.images]
        out = a.out or os.path.join(os.path.dirname(os.path.abspath(a.report or ".")), "sheet.jpg")
        cols, rows = sheet(items, out, a.cols)
    except (OSError, KeyError, ValueError) as e:
        print(f"contact_sheet: {type(e).__name__}: {e}", file=sys.stderr)
        return 2
    print(f"{os.path.abspath(out)} ({cols}x{rows})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
