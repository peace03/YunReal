#!/usr/bin/env python3
"""Draws a text crash report (or a line range of it) as a small JPG for the docs.

Usage: report_to_jpg.py <report.txt|yaml> <out.jpg> [first_line last_line] [--title TEXT]
"""
import argparse
import textwrap

from PIL import Image, ImageDraw, ImageFont


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("source")
    ap.add_argument("out")
    ap.add_argument("lines", nargs="*", type=int)
    ap.add_argument("--title", default="")
    args = ap.parse_args()
    with open(args.source, encoding="utf-8", errors="replace") as f:
        rows = f.read().splitlines()
    if args.lines:
        rows = rows[args.lines[0] - 1 : args.lines[1]]
    wrapped = [args.title, ""] if args.title else []
    for row in rows:
        wrapped += textwrap.wrap(row, 112, subsequent_indent="      ", drop_whitespace=False) or [""]
    font = ImageFont.truetype("consola.ttf", 15)
    img = Image.new("RGB", (960, 18 * len(wrapped) + 24), (24, 26, 30))
    draw = ImageDraw.Draw(img)
    for i, row in enumerate(wrapped):
        hot = any(k in row for k in ("USE-AFTER-FREE", "write_invalid", "INCOMPLETE", "Injected"))
        draw.text((12, 12 + 18 * i), row, font=font, fill=(255, 176, 96) if hot else (214, 218, 224))
    img.save(args.out, quality=88)


if __name__ == "__main__":
    main()
