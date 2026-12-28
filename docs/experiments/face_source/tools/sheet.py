"""Labelled comparison sheets (renders only). python -I sheet.py <render dir> <out dir>"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

D, OUT = sys.argv[1:3]; os.makedirs(OUT, exist_ok=True)
F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s)
ROWS = [("j4b", "기준: 엔진 J-4b"), ("gnm", "후보 A: GNM Head v4 Apache-2.0"), ("ict", "후보 B: ICT-FaceKit MIT"), ("mpfb", "후보 C: MPFB hm08 CC0 · 중단")]
VIEW = {"front": "정면", "q45": "45도", "side": "측면", "face": "얼굴"}


def sheet(path, title, cols, w, h, rows=ROWS):
    head, bar = 44, 26; s = Image.new("RGB", (w * len(cols), head + (h + bar) * len(rows)), (18, 19, 22)); d = ImageDraw.Draw(s)
    d.text((10, 9), title, font=F(20), fill=(240, 240, 240))
    for r, (k, label) in enumerate(rows):
        for c, (kind, view) in enumerate(cols):
            y = head + r * (h + bar); im = Image.open("%s/%s_%s_%s.png" % (D, k, kind, view)).convert("RGB").resize((w, h), Image.LANCZOS); s.paste(im, (c * w, y + bar))
            d.text((c * w + 6, y + 4), "%s · %s%s" % (label, VIEW.get(view, "눈"), "" if view == "eye" else (" · 민머리" if kind == "bald" else " · 단발")) if c == 0 else "%s%s" % (VIEW.get(view, "눈"), " · 단발" if kind == "hair" else ""), font=F(14), fill=(225, 225, 225))
    s.save(path, quality=88); print(path, s.size, os.path.getsize(path))


V = ["front", "q45", "side"]; NOTE = "같은 카메라·조명·렌즈(85 mm)·피부 재질, Cycles 128 샘플"
sheet(OUT + "/face_source_sheet.jpg", "무료 얼굴 원본 비교 — " + NOTE, [("bald", v) for v in V] + [("hair", v) for v in V], 360, 450)
sheet(OUT + "/face_source_faces.jpg", "단발 얼굴 확대 — 얼굴 칸만 150 mm 렌즈", [("hair", "face"), ("hair", "front")], 640, 800)
sheet(OUT + "/face_source_eyes.jpg", "눈 확대 (330 mm 렌즈, 머리카락 없음)", [("bald", "eye")], 1000, 500)
