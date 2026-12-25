#!/usr/bin/env python3
"""Charts and contact sheets for a long_qa output folder (PIL only).

  python -P tools/long_qa/report.py --matrix <out>/matrix.json ... --out <dir> [--prefix i5_]
Writes <prefix>matrix.png (axis score per clean run / fault), and for each --run <out>/gate.json a
<prefix><name>_physics.png and <prefix><name>_frames.jpg.
"""
from __future__ import annotations

import argparse
import json
import os
import sys

from PIL import Image, ImageDraw, ImageFont

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
AXES = ("visual", "consistency", "physics", "action")
FONT = os.path.join(REPO, "assets", "fonts", "noto_sans_kr")


def font(size):
    for name in sorted(os.listdir(FONT)) if os.path.isdir(FONT) else []:
        if name.lower().endswith((".ttf", ".otf")):
            return ImageFont.truetype(os.path.join(FONT, name), size)
    return ImageFont.load_default(size)


def matrix_chart(reports, path):
    """One row per run: four axis cells (green pass / red fail with score)."""
    rows = []
    for m in reports:
        for i, c in enumerate(m["clean"]):
            rows.append((os.path.basename(c["scene"]).split(".")[0], f"정상 {i + 1}", c, None))
        for f in m["faults"]:
            rows.append((os.path.basename(f["scene"]).split(".")[0], f["fault"], f, f))
    f, small = font(18), font(14)
    w, h = 1020, 70 + 26 * len(rows)
    img = Image.new("RGB", (w, h), (252, 252, 251))
    d = ImageDraw.Draw(img)
    d.text((16, 12), "품질 게이트 v2: 4축 점수 (초록 통과, 빨강 실패)", fill=(11, 11, 11), font=f)
    for k, name in enumerate(("시각", "일관성", "물리", "행동")):
        d.text((480 + k * 110, 44), name, fill=(82, 81, 78), font=small)
    d.text((930, 44), "판정", fill=(82, 81, 78), font=small)
    for i, (scene, label, run, fault) in enumerate(rows):
        y = 68 + i * 26
        d.text((16, y + 3), f"{scene}  {label}", fill=(11, 11, 11), font=small)
        for k, a in enumerate(AXES):
            v = run["axes"][a]
            box = [480 + k * 110, y, 480 + k * 110 + 100, y + 22]
            d.rectangle(box, fill=(12, 163, 12) if v["pass"] else (208, 59, 59))
            mark = " ◀" if fault and fault["expected_axis"] == a else ""
            d.text((box[0] + 8, y + 3), f"{v['score']:.1f}{mark}", fill=(255, 255, 255), font=small)
        if fault is None:
            text = "통과" if run["pass"] else "오탐"
        elif run["fault"] and fault["expected_axis"] is None:
            text = "대조 통과" if fault["caught"] else "대조 실패"
        else:
            text = "검출" if fault["caught"] else "놓침"
        d.text((930, y + 3), text, fill=(11, 11, 11), font=small)
    img.save(path)


def line_chart(d, box, series, label, color, limit=None):
    x0, y0, x1, y1 = box
    values = [v for _, v in series] + ([limit] if limit is not None else [])
    lo, hi = min(values + [0.0]), max(values + [1.0])
    tmax = max(t for t, _ in series) or 1.0
    pt = lambda t, v: (x0 + (x1 - x0) * t / tmax, y1 - (y1 - y0) * (v - lo) / (hi - lo))
    d.rectangle(box, outline=(200, 200, 196))
    if limit is not None:
        d.line([pt(0, limit), pt(tmax, limit)], fill=(208, 59, 59), width=1)
        d.text((x1 - 120, pt(0, limit)[1] + 2), f"한계 {limit:g}", fill=(208, 59, 59), font=font(13))
    d.line([pt(t, v) for t, v in series], fill=color, width=2)
    d.text((x0 + 6, y0 + 4), f"{label}  (최대 {max(v for _, v in series):.2f}, 최소 {min(v for _, v in series):.2f}, {tmax:.0f} s)",
           fill=(11, 11, 11), font=font(14))


def physics_chart(run, path, max_speed=20.0):
    img = Image.new("RGB", (1000, 460), (252, 252, 251))
    d = ImageDraw.Draw(img)
    trace = run["physics_trace"]
    line_chart(d, (20, 20, 980, 220), [(t, s) for t, s, _ in trace], "물리 최대 속력 m/s", (42, 120, 214), max_speed)
    line_chart(d, (20, 240, 980, 440), [(t, y) for t, _, y in trace], "가장 낮은 동적 바디 y (m)", (0, 110, 70))
    img.save(path)


def frame_sheet(run, path, width=420):
    """One row per camera, one column per time the camera was captured."""
    caps = [m for m in run["metrics"] if "capture" in m]
    cams = sorted({m["camera"] for m in caps})
    tags = list(dict.fromkeys(m["tag"] for m in caps))
    height = width * 9 // 16
    img = Image.new("RGB", (width * len(tags), (height + 22) * len(cams)), (20, 20, 20))
    d = ImageDraw.Draw(img)
    for m in caps:
        x, y = tags.index(m["tag"]) * width, cams.index(m["camera"]) * (height + 22)
        src = os.path.join(REPO, m["capture"])
        if os.path.exists(src):
            img.paste(Image.open(src).convert("RGB").resize((width, height)), (x, y + 22))
        d.text((x + 6, y + 3), f"{m['camera']}  {m['tag']} ({m['t']} s)", fill=(235, 235, 235), font=font(13))
    img.save(path, quality=88)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--matrix", nargs="*", default=[])
    ap.add_argument("--run", nargs="*", default=[], help="name=path/to/gate.json")
    ap.add_argument("--out", required=True)
    ap.add_argument("--prefix", default="i5_")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)

    def load(p):
        with open(p, encoding="utf-8") as f:
            return json.load(f)

    if a.matrix:
        matrix_chart([load(p) for p in a.matrix], os.path.join(a.out, a.prefix + "matrix.png"))
    for item in a.run:
        name, path = item.split("=", 1)
        run = load(path)
        physics_chart(run, os.path.join(a.out, f"{a.prefix}{name}_physics.png"))
        frame_sheet(run, os.path.join(a.out, f"{a.prefix}{name}_frames.jpg"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
