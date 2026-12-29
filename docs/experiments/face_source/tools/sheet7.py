"""Clay sheets. python -I sheet7.py clay <render dir> <out.jpg> <old head> <new head> <check json: title -> [[label, value], ..]>      grey clay, no reference in it
python -I sheet7.py overlay <render dir> <out.jpg> <old head> <new head> <outline_eval json> <outline picture dir> <views json>   reference with marked (green) and mesh outlines (red), and clay over the reference; local only
render dir: <head>_<face|front|q45|side|sideL>.png and <head>_cam_<head>_o_<view>.png"""
import json, sys
from PIL import Image, ImageDraw, ImageFont

MODE, D, OUT, A, B = sys.argv[1:6]; F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s); BG, FG = (18, 19, 22), (232, 232, 232); nm = lambda h: h.split("_")[0]; ko = {"left": "좌측면", "front": "정면", "right": "우측면"}
if MODE == "clay":
    V = (("face", "정면 근접"), ("q45", "45도"), ("sideL", "좌측면"), ("side", "우측면")); w, h = 640, 800; C = json.load(open(sys.argv[6], encoding="utf-8")); s = Image.new("RGB", (4 * w, 50 + 2 * (h + 32) + 40 + 34 * (max(map(len, C.values())) + 1)), BG); d = ImageDraw.Draw(s); d.text((10, 10), "회색 클레이(피부·화장·머리 없음): %s와 %s · 같은 카메라와 조명" % (nm(A), nm(B)), font=F(24), fill=FG); y = 50
    for n in (A, B):
        for k, (v, l) in enumerate(V): s.paste(Image.open("%s/%s_%s.png" % (D, n, v)).convert("RGB").resize((w, h), 1), (k * w, y + 32)); d.text((k * w + 8, y + 4), "%s · %s" % (nm(n), l), font=F(19), fill=FG)
        y += h + 32
    x = 12
    for t, rows in C.items():
        d.text((x, y + 12), t, font=F(21), fill=(255, 220, 140))
        for i, (a, b) in enumerate(rows): d.text((x, y + 46 + 34 * i), "%s  %s" % (a, b), font=F(19), fill=FG)
        x += 4 * w // len(C)
else:
    E = json.load(open(sys.argv[6])); P, V = sys.argv[7], json.load(open(sys.argv[8])); w, h = 760, 860; s = Image.new("RGB", (4 * w, 50 + 3 * (h + 66)), BG); d = ImageDraw.Draw(s); d.text((10, 10), "3면 윤곽: 초록 = 참조에서 뽑은 선, 빨강 = 메시의 가려짐 윤곽 · 자세만 강체로 맞춘 뒤 비교 · 로컬 전용(커밋·업로드 금지)", font=F(24), fill=FG); y = 50; names = {"jaw": "턱선", "brow": "이마", "profile": "옆선", "ear": "귀"}
    box = {"left": (10, 150, 380, 569), "front": (55, 150, 425, 569), "right": (72, 150, 442, 569)}
    for v in V:
        b = box[v["name"]]; ref = Image.open(v["image"]).convert("RGB")
        for k, n in enumerate((A, B)):
            q = Image.open("%s/ol_%s_%s.png" % (P, n, v["name"])); r = q.width / ref.width; s.paste(q.crop([int(i * r) for i in b]).resize((w, h), 1), (2 * k * w, y + 62)); c = Image.open("%s/%s_cam_%s_o_%s.png" % (D, n, n, v["name"])).convert("RGB"); r = c.width / ref.width; c = c.crop([int(i * r) for i in b]).resize((w, h), 1); s.paste(Image.blend(ref.crop(b).resize((w, h), 3), c, 0.5), ((2 * k + 1) * w, y + 62)); e = E[n][v["name"]]["fit"]
            d.text((2 * k * w + 8, y + 4), "%s · %s 윤곽" % (ko[v["name"]], nm(n)), font=F(21), fill=FG); d.text((2 * k * w + 8, y + 33), "평균 / 95% px: " + ", ".join("%s %.2f / %.2f" % (names[a], x[0], x[1]) for a, x in e.items() if x and a in names), font=F(18), fill=(190, 200, 210)); d.text(((2 * k + 1) * w + 8, y + 4), "%s 클레이 50 % 겹침".replace("% 겹", "%% 겹") % nm(n), font=F(21), fill=FG)
        y += h + 66
s.save(OUT, quality=91); print(OUT, s.size)
