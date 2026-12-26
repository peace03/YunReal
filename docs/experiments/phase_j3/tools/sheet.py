"""Labelled contact sheet: python -P sheet.py out.jpg columns "label=path" ..."""
import sys

from PIL import Image, ImageDraw, ImageFont

out, cols, *items = sys.argv[1:]
cols = int(cols)
pics = [(i.split("=", 1)[0], Image.open(i.split("=", 1)[1]).convert("RGB")) for i in items]
w, h = pics[0][1].size
sheet = Image.new("RGB", (w * cols, h * -(-len(pics) // cols)))
draw = ImageDraw.Draw(sheet)
font = ImageFont.truetype("malgun.ttf", max(18, w // 26))
for k, (label, im) in enumerate(pics):
    x, y = k % cols * w, k // cols * h
    sheet.paste(im.resize((w, h), Image.LANCZOS), (x, y))
    if label:
        box = draw.textbbox((x + 14, y + 10), label, font=font)
        draw.rectangle((box[0] - 8, box[1] - 5, box[2] + 8, box[3] + 5), fill=(0, 0, 0))
        draw.text((x + 14, y + 10), label, font=font, fill=(255, 255, 255))
sheet.save(out, quality=88)
