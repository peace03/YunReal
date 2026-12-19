"""전/후 캡처(lit.png)를 시점별로 나란히 붙여 한 장의 JPG 로 만든다.
python compose_pairs.py <before_dir> <after_dir> <out.jpg> view1,view2,... [라벨전] [라벨후] [폭]"""
import sys
from PIL import Image, ImageDraw, ImageFont

before, after, out, views = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4].split(",")
lb = sys.argv[5] if len(sys.argv) > 5 else "before"
la = sys.argv[6] if len(sys.argv) > 6 else "after"
w = int(sys.argv[7]) if len(sys.argv) > 7 else 960
try:
    font = ImageFont.truetype("malgun.ttf", 22)
except OSError:
    font = ImageFont.load_default()
tiles = []
for v in views:
    a = Image.open(f"{before}/{v}/lit.png").convert("RGB")
    b = Image.open(f"{after}/{v}/lit.png").convert("RGB")
    h = round(a.height * w / a.width)
    a, b = a.resize((w, h), Image.LANCZOS), b.resize((w, h), Image.LANCZOS)
    row = Image.new("RGB", (w * 2 + 8, h + 34), (24, 24, 24))
    row.paste(a, (0, 34)); row.paste(b, (w + 8, 34))
    d = ImageDraw.Draw(row)
    d.text((8, 5), f"{v} — {lb}", fill=(235, 235, 235), font=font)
    d.text((w + 16, 5), f"{v} — {la}", fill=(235, 235, 235), font=font)
    tiles.append(row)
sheet = Image.new("RGB", (tiles[0].width, sum(t.height for t in tiles) + 6 * (len(tiles) - 1)), (24, 24, 24))
y = 0
for t in tiles:
    sheet.paste(t, (0, y)); y += t.height + 6
sheet.save(out, quality=88)
