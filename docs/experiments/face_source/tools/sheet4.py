"""v3p (head fitted to a picture) against v4. Local sheet only: both come from the picture, never commit the output.
python -I sheet4.py <render dir> <out.jpg>"""
import sys
from PIL import Image, ImageDraw, ImageFont

D, OUT = sys.argv[1:3]; F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s); im = lambda n, v: Image.open("%s/%s_hair_%s.png" % (D, n, v)).convert("RGB")
WHO = (("v3p", "v3 마"), ("v4", "v4")); V = (("front", "정면"), ("q45", "45도"), ("side", "측면"), ("face", "얼굴 근접 (150 mm)")); C = 480
SPOT = (("눈", 0.34, 0.36), ("볼", 0.29, 0.50), ("코", 0.50, 0.49), ("입", 0.50, 0.65), ("앞머리", 0.33, 0.17)); rows = []
for n, t in WHO: rows.append((600, 750, [(t + " · " + k, im(n, v)) for v, k in V]))
for n, t in WHO:
    a = im(n, "face"); w, h = a.size; rows.append((C, C, [(t + " · " + k + " · 1:1", a.crop((int(x * w) - C // 2, int(y * h) - C // 2, int(x * w) + C // 2, int(y * h) + C // 2))) for k, x, y in SPOT]))
s = Image.new("RGB", (2400, 48 + sum(h + 28 for _, h, _ in rows)), (18, 19, 22)); d = ImageDraw.Draw(s); d.text((10, 10), "GNM 얼굴 마: v3와 v4 · 같은 카메라·조명·렌즈(85 mm)·샘플 · 아래 두 줄은 근접 렌더의 1:1 화소 크롭", font=F(21), fill=(232, 232, 232)); y = 48
for w, h, r in rows:
    for c, (label, i) in enumerate(r): s.paste(i if i.size == (w, h) else i.resize((w, h), Image.LANCZOS), (c * w, y + 28)); d.text((c * w + 7, y + 4), label, font=F(16), fill=(232, 232, 232))
    y += h + 28
s.save(OUT, quality=91); print(OUT, s.size)
