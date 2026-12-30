"""One version against the next (v5 and v6 unless --heads says otherwise): the older light and the three point light kept apart, and the overlay on the three matched views in a file of its own.
Local sheets only: both heads come from a picture, never commit the output.
python -I sheet6.py <render dir> <out.jpg>                                    comparison sheet
python -I sheet6.py <render dir> <out.jpg> <views json> <errors json>    overlay sheet; errors = {"head": {"view": {group: px}}, ...}
add --parts for between the eyes, under the eyes, bridge and lips: 1:1 crops in the comparison sheet, picture against <head>_hair_cam_big.png (front view at 5x) in the overlay sheet
add --heads v6,v7 for another pair, --corner <checks json> for two more rows with the corners of the eyes: <head>_bad_{clay,wire}.png, eyes over the whole width; json = [line of text, ..]
render dir: <head>_hair_<view><tag>.png, for the overlay <head>_hair_cam_<head>_hair_<view>.png"""
import json, sys
from PIL import Image, ImageDraw, ImageFont

W = ("v5", "v6")
if "--heads" in sys.argv: i = sys.argv.index("--heads"); W = tuple(sys.argv[i + 1].split(",")); del sys.argv[i:i + 2]
CO = None
if "--corner" in sys.argv: i = sys.argv.index("--corner"); CO = json.load(open(sys.argv[i + 1], encoding="utf-8")); del sys.argv[i:i + 2]
PARTS = "--parts" in sys.argv; sys.argv = [a for a in sys.argv if a != "--parts"]
D, OUT = sys.argv[1:3]; F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s); BG, FG = (18, 19, 22), (232, 232, 232)
if len(sys.argv) > 3:
    V = json.load(open(sys.argv[3])); E = json.load(open(sys.argv[4], encoding="utf-8")); pics = [Image.open(v["image"]).convert("RGB") for v in V]; cw, ch = 640, round(640 * pics[0].height / pics[0].width); s = Image.new("RGB", (cw * 5, 60 + 3 * (ch + 34) + 480 + PARTS * 2640), BG); d = ImageDraw.Draw(s)
    d.text((12, 12), "참조 3면과 정렬 카메라 렌더의 50 % 겹침 · 로컬 전용(커밋·업로드 금지)", font=F(28), fill=FG); y = 60; ko = {"left": "좌측면", "front": "정면", "right": "우측면"}; ks = {"geo": "표면점 중앙값", "eyes": "눈", "brows": "눈썹", "nose": "코", "mouth": "입", "jaw": "턱선", "all": "랜드마크 전체", "outline": "옆 윤곽선"}
    for v, p in zip(V, pics):
        p = p.resize((cw, ch), 3); R = [Image.open("%s/%s_hair_cam_%s_hair_%s.png" % (D, n, n, v["name"])).convert("RGB").resize((cw, ch), 1) for n in W]
        for k, (t, i) in enumerate((("참조", p), (W[0], R[0]), (W[0] + " 겹침", Image.blend(p, R[0], 0.5)), (W[1], R[1]), (W[1] + " 겹침", Image.blend(p, R[1], 0.5)))): s.paste(i, (k * cw, y + 34)); d.text((k * cw + 8, y + 3), "%s · %s" % (ko[v["name"]], t), font=F(21), fill=FG)
        y += ch + 34
    d.text((12, y + 10), "오차(px, 참조 패널 448×756 기준, 약 2 px = 1 mm, 작을수록 가까움). %s·%s 모두 머리카락이 있는 렌더로, 같은 절차로 측정" % W, font=F(24), fill=FG)
    for c, k in enumerate([None] + list(ks)):
        d.text((12 + (0 if c == 0 else 300 + (c - 1) * 330), y + 60), "" if k is None else ks[k], font=F(23), fill=FG)
        for q, (v, n) in enumerate((v["name"], n) for v in V for n in W): d.text((12 + (0 if c == 0 else 300 + (c - 1) * 330), y + 108 + q * 50), "%s %s" % (ko[v], n) if k is None else str(E[n][v].get(k, "-")), font=F(23), fill=FG if n == W[1] else (150, 150, 155))
    if PARTS:  # same place, same scale, front view
        y += 480; p = pics[1]; p = p.resize((p.width * 5, p.height * 5), 3); I = [("참조", p)] + [(n, Image.open("%s/%s_hair_cam_big.png" % (D, n)).convert("RGB").resize(p.size, 1)) for n in W]
        for l, (a, b, c, e), z in (("눈 사이", (105, 255, 335, 335), 1066), ("눈 밑", (105, 300, 335, 365), 1066), ("콧대", (165, 255, 280, 420), 760), ("입술", (150, 400, 290, 490), 1066)):
            h = round(z * (e - b) / (c - a))
            for k, (n, i) in enumerate(I): s.paste(i.crop((a * 5, b * 5, c * 5, e * 5)).resize((z, h), 1), (k * 1067, y + 34)); d.text((k * 1067 + 8, y + 3), "%s · %s" % (l, n), font=F(21), fill=FG)
            y += h + 40
    s.save(OUT, quality=90); print(OUT, s.size); sys.exit()
V = (("front", "정면"), ("q45", "45도"), ("side", "측면"), ("face", "근접(150 mm)")); C = 480; SPOT = (("눈", 0.34, 0.37), ("볼", 0.27, 0.50), ("코", 0.50, 0.50), ("입", 0.50, 0.68), ("앞머리", 0.33, 0.17)); H = 48 + 2 * (44 + 2 * (750 + 28) + 2 * (C + 28)) + (44 + 2 * 828 + 34 * len(CO) + 16 if CO else 0)
if PARTS: SPOT = (("눈 사이", 0.5, 0.36), ("눈 밑", 0.33, 0.41), ("콧대", 0.5, 0.48), ("입술", 0.5, 0.68))
s = Image.new("RGB", (2400, H), BG); d = ImageDraw.Draw(s); d.text((10, 10), "GNM 얼굴: %s와 %s · 같은 카메라, 렌즈 85 mm, 같은 샘플 수 · 크롭은 근접 렌더의 1:1 화소" % W, font=F(22), fill=FG); y = 48
for tag, t in (("", "기존 조명"), ("_3p", "3점 조명(45도 주광 + 약한 보조광 + 뒤쪽 테두리광)")):
    d.rectangle((0, y, 2400, y + 40), fill=(52, 60, 74)); d.text((10, y + 5), t, font=F(22), fill=(255, 255, 255)); y += 44; im = lambda n, v: Image.open("%s/%s_hair_%s%s.png" % (D, n, v, tag)).convert("RGB")
    for n in W:
        for k, (v, l) in enumerate(V): s.paste(im(n, v).resize((600, 750), 1), (k * 600, y + 28)); d.text((k * 600 + 7, y + 4), "%s · %s" % (n, l), font=F(16), fill=FG)
        y += 778
    for n in W:
        a = im(n, "face"); w, h = a.size
        for k, (l, cx, cy) in enumerate(SPOT): X = 2400 // len(SPOT); s.paste(a.crop((int(cx * w) - X // 2, int(cy * h) - C // 2, int(cx * w) + X // 2, int(cy * h) + C // 2)), (k * X, y + 28)); d.text((k * X + 7, y + 4), "%s · %s · 1:1" % (n, l), font=F(16), fill=FG)
        y += C + 28
if CO:
    d.rectangle((0, y, 2400, y + 40), fill=(52, 60, 74)); d.text((10, y + 5), "눈 모서리 메시 · 위 클레이, 아래 삼각형 선(빨강 = 서로 뚫거나 뒤집힌 면)", font=F(22), fill=(255, 255, 255)); y += 44
    for k, m in enumerate(("clay", "wire")):
        for j, n in enumerate(W): a = Image.open("%s/%s_bad_%s.png" % (D, n, m)).convert("RGB"); s.paste(a.resize((1190, 800), 1), (j * 1210, y + 28)); d.text((j * 1210 + 7, y + 4), "%s · 눈 안쪽·바깥쪽 모서리" % n, font=F(16), fill=FG)
        y += 828
    for l in CO: d.text((12, y + 8), l, font=F(22), fill=FG); y += 34
s.save(OUT, quality=91); print(OUT, s.size)
