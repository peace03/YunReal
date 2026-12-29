"""v4 against v5: the older light and the three point light kept apart, and the overlay on the matched picture in a file of its own.
Local sheets only: both heads come from a picture, never commit the output.
python -I sheet5.py <render dir> <out.jpg>                                    comparison sheet
python -I sheet5.py <render dir> <out.jpg> <picture> <errors json>   overlay sheet; errors = {"row label": {group: px}, ...}"""
import json, sys
from PIL import Image, ImageDraw, ImageFont

D, OUT = sys.argv[1:3]; F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s); W = "v4", "v5"; BG, FG = (18, 19, 22), (232, 232, 232)
if len(sys.argv) > 3:
    pic = Image.open(sys.argv[3]).convert("RGB"); w, h = pic.size; S = 960 / w; size = (960, round(h * S)); pic = pic.resize(size, 3); E = json.load(open(sys.argv[4], encoding="utf-8")); s = Image.new("RGB", (2880, 60 + 2 * (size[1] + 34) + 320), BG); d = ImageDraw.Draw(s)
    d.text((12, 14), "참고 이미지와 정렬 카메라 렌더의 50 % 겹침 · 로컬 전용(커밋·업로드 금지)", font=F(26), fill=FG); y = 60
    for n in W:
        r = Image.open("%s/%s_hair_cam%sx.png" % (D, n, n)).convert("RGB").resize(size, 3)
        for k, (t, i) in enumerate((("참고 이미지", pic), (n + " 정렬 카메라", r), (n + " 50 % 겹침", Image.blend(pic, r, 0.5)))): s.paste(i, (k * 960, y + 34)); d.text((k * 960 + 8, y + 4), t, font=F(20), fill=FG)
        y += size[1] + 34
    rows = list(next(iter(E.values()))); d.text((12, y + 10), "랜드마크 오차(px, 참고 이미지 해상도 기준, 작을수록 가까움)", font=F(22), fill=FG)
    for c, k in enumerate([""] + rows):
        for q, n in enumerate(("",) + tuple(E)): d.text((12 + (0 if c == 0 else 620 + (c - 1) * 310), y + 52 + q * 44), (n if c == 0 else k if q == 0 else str(E[n].get(k, "-"))), font=F(21), fill=FG)
    s.save(OUT, quality=90); print(OUT, s.size); sys.exit()
V = (("front", "정면"), ("q45", "45도"), ("side", "측면"), ("face", "근접(150 mm)")); C = 480; SPOT = (("눈", 0.34, 0.37), ("볼", 0.27, 0.50), ("코", 0.50, 0.50), ("입", 0.50, 0.65), ("앞머리", 0.33, 0.17)); H = 48 + 2 * (44 + 2 * (750 + 28) + 2 * (C + 28))
s = Image.new("RGB", (2400, H), BG); d = ImageDraw.Draw(s); d.text((10, 10), "GNM 얼굴: v4와 v5 · 같은 카메라, 렌즈 85 mm, 같은 샘플 수 · 크롭은 근접 렌더의 1:1 화소", font=F(22), fill=FG); y = 48
for tag, t in (("", "기존 조명"), ("_3p", "3점 조명(45도 주광 + 약한 보조광 + 뒤쪽 테두리광)")):
    d.rectangle((0, y, 2400, y + 40), fill=(52, 60, 74)); d.text((10, y + 5), t, font=F(22), fill=(255, 255, 255)); y += 44; im = lambda n, v: Image.open("%s/%s_hair_%s%s.png" % (D, n, v, tag)).convert("RGB")
    for n in W:
        for k, (v, l) in enumerate(V): s.paste(im(n, v).resize((600, 750), 1), (k * 600, y + 28)); d.text((k * 600 + 7, y + 4), "%s · %s" % (n, l), font=F(16), fill=FG)
        y += 778
    for n in W:
        a = im(n, "face"); w, h = a.size
        for k, (l, cx, cy) in enumerate(SPOT): s.paste(a.crop((int(cx * w) - C // 2, int(cy * h) - C // 2, int(cx * w) + C // 2, int(cy * h) + C // 2)), (k * C, y + 28)); d.text((k * C + 7, y + 4), "%s · %s · 1:1" % (n, l), font=F(16), fill=FG)
        y += C + 28
s.save(OUT, quality=91); print(OUT, s.size)
