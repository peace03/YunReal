# Documentation images only (not part of the scene): per-item comparison sheets for LOG_D4.md.
# Each (d) checklist item gets one sheet: concept | D3 (previous) | D4, all from the concept angle
# (review_cam), cropped to the region the item is scored on. Also converts D4 captures to jpg.
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d4.py
import os
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
OUT = os.path.join(BASE, "scene_d", "out")
SHOTS = os.path.join(BASE, "shots")
CONCEPT = os.path.join(BASE, "concept", "concept_cabin_dusk.jpg")
D_PREV = os.path.join(SHOTS, "d3_final_close_1080p.jpg")
D4 = os.path.join(OUT, "d4_final_close", "lit.png")

# item -> (title, concept crop, render crop) as fractions (x0, y0, x1, y1)
ITEMS = [
    ("1 구도·실루엣", (0, 0, 1, 1), (0, 0, 1, 1)),
    ("2 재질 디테일", (0.30, 0.30, 0.95, 0.95), (0.50, 0.30, 1.00, 1.00)),
    ("3 식생", (0, 0, 1, 1), (0, 0, 1, 1)),
    ("4 조명", (0, 0, 1, 0.6), (0, 0, 1, 0.6)),
    ("5 대기", (0.20, 0.10, 0.70, 0.60), (0.30, 0.00, 0.85, 0.60)),
    ("6 접지", (0.35, 0.55, 0.95, 0.95), (0.55, 0.55, 1.00, 0.92)),
    ("7 무결함", (0.25, 0.25, 0.75, 0.75), (0.25, 0.25, 0.75, 0.75)),
]
CELL_W, CELL_H = 760, 560


def font(size):
    for f in ("malgunbd.ttf", "malgun.ttf"):
        try:
            return ImageFont.truetype(f, size)
        except OSError:
            pass
    return ImageFont.load_default()


def crop(img, fr):
    w, h = img.size
    return img.crop((int(fr[0] * w), int(fr[1] * h), int(fr[2] * w), int(fr[3] * h)))


def fit(img):
    s = min(CELL_W / img.width, CELL_H / img.height)
    return img.resize((max(1, int(img.width * s)), max(1, int(img.height * s))), Image.LANCZOS)


def main():
    concept = Image.open(CONCEPT).convert("RGB")
    prev = Image.open(D_PREV).convert("RGB")
    cur = Image.open(D4).convert("RGB")
    f = font(24)
    for i, (title, cfr, rfr) in enumerate(ITEMS, 1):
        sheet = Image.new("RGB", (CELL_W * 3, CELL_H), "black")
        g = ImageDraw.Draw(sheet)
        for k, (img, fr, label) in enumerate(((concept, cfr, "시안"), (prev, rfr, "D3 (이전)"), (cur, rfr, "D4 (이번)"))):
            c = fit(crop(img, fr))
            x = k * CELL_W + (CELL_W - c.width) // 2
            y = (CELL_H - c.height) // 2
            sheet.paste(c, (x, y))
            text = f"{title} · {label}"
            tw = g.textlength(text, font=f)
            g.rectangle((k * CELL_W + 8, 8, k * CELL_W + 20 + tw, 44), fill=(0, 0, 0))
            g.text((k * CELL_W + 14, 10), text, font=f, fill="white")
        sheet.save(os.path.join(SHOTS, f"d4_item{i}.jpg"), quality=88)
    # extra pairs D3 | D4 from the other review angles (far-forest mountains, cabin detail)
    for name, prev_name, cur_name, title in (("d4_far_forest.jpg", "d3_final_lake_1080p.jpg", "d4_final_lake", "원경 산 사면 나무"),
                                             ("d4_cabin_detail.jpg", "d3_final_close_1080p.jpg", "d4_final_close", "오두막 디테일")):
        a = Image.open(os.path.join(SHOTS, prev_name)).convert("RGB")
        b = Image.open(os.path.join(OUT, cur_name, "lit.png")).convert("RGB")
        if name == "d4_cabin_detail.jpg":
            a, b = crop(a, (0.55, 0.30, 1.0, 0.75)), crop(b, (0.55, 0.30, 1.0, 0.75))
        sheet = Image.new("RGB", (CELL_W * 2, CELL_H), "black")
        g = ImageDraw.Draw(sheet)
        for k, (img, label) in enumerate(((a, "D3 (이전)"), (b, "D4 (이번)"))):
            c = fit(img)
            sheet.paste(c, (k * CELL_W + (CELL_W - c.width) // 2, (CELL_H - c.height) // 2))
            text = f"{title} · {label}"
            tw = g.textlength(text, font=f)
            g.rectangle((k * CELL_W + 8, 8, k * CELL_W + 20 + tw, 44), fill=(0, 0, 0))
            g.text((k * CELL_W + 14, 10), text, font=f, fill="white")
        sheet.save(os.path.join(SHOTS, name), quality=88)
    for n in ("close", "player", "lake", "overview", "forest", "cabin"):
        Image.open(os.path.join(OUT, f"d4_final_{n}", "lit.png")).convert("RGB").save(
            os.path.join(SHOTS, f"d4_final_{n}_1080p.jpg"), quality=88)
    walk = os.path.join(OUT, "window_walk_d4")
    names = ["0_start", "1_after_w", "2_after_d", "3_after_s", "4_after_a", "5_turn_e_then_w"]
    labels = ["시작", "W 3초", "D 1.5초", "S 1.5초", "A 1.5초", "E 회전 + W 2.5초"]
    if all(os.path.exists(os.path.join(walk, n + ".png")) for n in names):
        sheet = Image.new("RGB", (640 * 3, 360 * 2), "black")
        g = ImageDraw.Draw(sheet)
        for i, (n, lab) in enumerate(zip(names, labels)):
            im = Image.open(os.path.join(walk, n + ".png")).convert("RGB").resize((640, 360), Image.LANCZOS)
            x, y = (i % 3) * 640, (i // 3) * 360
            sheet.paste(im, (x, y))
            tw = g.textlength(lab, font=f)
            g.rectangle((x + 8, y + 8, x + 20 + tw, y + 44), fill=(0, 0, 0))
            g.text((x + 14, y + 10), lab, font=f, fill="white")
        sheet.save(os.path.join(SHOTS, "d4_window_wasd.jpg"), quality=85)


if __name__ == "__main__":
    main()
