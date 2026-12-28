"""Old A against new A (renders only). python -I sheet2.py <old dir> <new dir> <1:1 tile sheet> <map dir> <out dir>"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

OLD, NEW, TILES, MAPS, OUT = sys.argv[1:6]; F = lambda s: ImageFont.truetype("C:/Windows/Fonts/malgun.ttf", s); L = Image.LANCZOS; BG, FG = (18, 19, 22), (232, 232, 232); im = lambda p: Image.open(p).convert("RGB")


def grid(path, title, rows, w, h, tail=None):
    n = max(len(r) for r in rows); H = 48 + len(rows) * (h + 28); s = Image.new("RGB", (n * w, H + (tail.height * n * w // tail.width if tail else 0)), BG); d = ImageDraw.Draw(s); d.text((10, 10), title, font=F(21), fill=FG)
    for r, row in enumerate(rows):
        for c, (label, i) in enumerate(row): y = 48 + r * (h + 28); s.paste(i if i.size == (w, h) else i.resize((w, h), L), (c * w, y + 28)); d.text((c * w + 7, y + 4), label, font=F(16), fill=FG)
    if tail: s.paste(tail if tail.width == n * w else tail.resize((n * w, tail.height * n * w // tail.width), L), (0, H))
    s.save(path, quality=90); print(path, s.size, os.path.getsize(path))


V = (("front", "정면"), ("q45", "45도"), ("side", "측면"), ("face", "얼굴 근접 (150 mm)"))
grid(OUT + "/face_source_v2_sheet.jpg", "GNM 얼굴 A: 이전과 새 버전 · 같은 카메라·조명·렌즈(85 mm)·샘플 · 아래 두 줄은 얼굴 근접 렌더의 1:1 화소 크롭", [[(t + " · " + k, im("%s/%s_hair_%s.png" % (d, n, v))) for v, k in V] for t, d, n in (("이전 A", OLD, "a1"), ("새 A", NEW, "f1"))], 600, 750, im(TILES))
grid(OUT + "/face_source_v2_faces.jpg", "얼굴 근접 1600×2000 원본 화소 · 왼쪽 이전 A, 오른쪽 새 A", [[("이전 A", im(OLD + "/a1_hair_face.png")), ("새 A", im(NEW + "/f1_hair_face.png"))]], 1600, 2000)
m = im(NEW + "/f1_bald_face_maps.png"); p = lambda n: im(MAPS + "/" + n).resize((600, 600), L); q = lambda x, y: m.crop((x, y, x + 600, y + 600)); lash = Image.open(MAPS + "/lash_cards.png"); a = Image.new("RGB", lash.size, (225, 215, 205)); a.paste(lash, (0, 0), lash)
grid(OUT + "/face_source_v2_maps.jpg", "GNM UV에 베이크한 피부 맵과 속눈썹 알파 카드 · 윗줄은 이 맵과 카드만 쓴 렌더의 1:1 크롭", [[("맵·카드 렌더 · 눈", q(230, 460)), ("맵·카드 렌더 · 코·볼", q(640, 800)), ("맵·카드 렌더 · 입·턱", q(560, 1150)), ("속눈썹 카드 아틀라스 일부", a.crop((0, 0, 768, 768)))], [("알베도 4096", p("skin_albedo.png")), ("탄젠트 노멀 4096", p("skin_normal.png")), ("거칠기 / 스페큘러 / 코트", p("skin_rsc.png")), ("혈색 / 번들거림 / 모공 마스크", p("skin_zones.png"))]], 600, 600)
