"""v2 against v3, and the v3 candidates side by side (renders only, never the reference). The head fitted to a picture
only joins in with "local" as 4th argument: that sheet must not be committed. python -I sheet3.py <render dir> <pick> <out dir> [local]"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

D, PICK, OUT = sys.argv[1:4]; FIT = ["v3p"] if sys.argv[4:] == ["local"] else []; F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s); BG, FG = (18, 19, 22), (232, 232, 232)
im = lambda n, v: Image.open("%s/%s_hair_%s.png" % (D, n, v)).convert("RGB")
NAME = {"f1": "v2", "v3a": "가 (글 특징)", "v3b": "나 (글 특징)", "v3c": "다 (글 특징)", "v3d": "라 (글 특징)", "v3p": "마 (사진 피팅)"}


def grid(path, title, bands):
    """bands: list of (rows of (label, image), cell width, cell height)"""
    W = max(len(r) * w for rows, w, h in bands for r in rows); H = 48 + sum(len(rows) * (h + 28) for rows, w, h in bands); s = Image.new("RGB", (W, H), BG); d = ImageDraw.Draw(s); d.text((10, 10), title, font=F(21), fill=FG); y = 48
    for rows, w, h in bands:
        for row in rows:
            for c, (label, i) in enumerate(row): s.paste(i if i.size == (w, h) else i.resize((w, h), Image.LANCZOS), (c * w, y + 28)); d.text((c * w + 7, y + 4), label, font=F(16), fill=FG)
            y += h + 28
    s.save(path, quality=90); print(path, s.size, os.path.getsize(path))


V = (("front", "정면"), ("q45", "45도"), ("side", "측면"), ("face", "얼굴 근접 (150 mm)")); C = 480
SPOT = (("눈", 0.34, 0.36), ("볼", 0.29, 0.50), ("코", 0.50, 0.49), ("입", 0.50, 0.63), ("앞머리", 0.36, 0.17))


def crops(n):
    a = im(n, "face"); w, h = a.size; r = []
    for k, x, y in SPOT: x, y = int(x * w - C / 2), int(y * h - C / 2); r.append(("%s · %s · 1:1" % (NAME[n], k), a.crop((x, y, x + C, y + C))))
    return r


two = ["f1", PICK] + FIT
grid(OUT + "/face_source_v3_sheet.jpg", "GNM 얼굴 A: v2와 v3 · 같은 카메라·조명·렌즈(85 mm)·샘플 · 아래 줄들은 근접 렌더의 1:1 화소 크롭", [([[(NAME[n] + " · " + k, im(n, v)) for v, k in V] for n in two], 600, 750), ([crops(n) for n in two], C, C)])
all5 = ["f1", "v3a", "v3b", "v3c", "v3d"] + FIT
grid(OUT + "/face_source_v3_candidates.jpg", "v3 후보와 v2 · 같은 카메라·조명·렌즈·샘플", [([[(NAME[n] + " · " + k, im(n, v)) for n in all5] for v, k in V], 480, 600), ([[crops(n)[0] for n in all5]], C, C)])
