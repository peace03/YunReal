# Documentation images only (not part of the scene): per-item comparison sheets for LOG_D5.md.
# Each (d) checklist item gets one sheet: concept | D4 (previous) | D5, all from the concept angle
# (review_cam), cropped to the region the item is scored on. Also converts D5 captures to jpg and
# builds the window-glass before/after sheets (probe captures of D4 vs D5 from the same camera).
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d5.py
import os
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
OUT = os.path.join(BASE, "scene_d", "out")
SHOTS = os.path.join(BASE, "shots")
CONCEPT = os.path.join(BASE, "concept", "concept_cabin_dusk.jpg")
D_PREV = os.path.join(SHOTS, "d4_final_close_1080p.jpg")
D5 = os.path.join(OUT, "d5_final_close", "lit.png")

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


def sheet_of(cells, f):
    """cells: [(image, label)] -> one row sheet with a label box per cell."""
    sheet = Image.new("RGB", (CELL_W * len(cells), CELL_H), "black")
    g = ImageDraw.Draw(sheet)
    for k, (img, text) in enumerate(cells):
        c = fit(img)
        sheet.paste(c, (k * CELL_W + (CELL_W - c.width) // 2, (CELL_H - c.height) // 2))
        tw = g.textlength(text, font=f)
        g.rectangle((k * CELL_W + 8, 8, k * CELL_W + 20 + tw, 44), fill=(0, 0, 0))
        g.text((k * CELL_W + 14, 10), text, font=f, fill="white")
    return sheet


def lit(name):
    return Image.open(os.path.join(OUT, name, "lit.png")).convert("RGB")


def main():
    concept = Image.open(CONCEPT).convert("RGB")
    prev = Image.open(D_PREV).convert("RGB")
    cur = Image.open(D5).convert("RGB")
    f = font(24)
    for i, (title, cfr, rfr) in enumerate(ITEMS, 1):
        cells = [(crop(concept, cfr), f"{title} · 시안"), (crop(prev, rfr), f"{title} · D4 (이전)"),
                 (crop(cur, rfr), f"{title} · D5 (이번)")]
        sheet_of(cells, f).save(os.path.join(SHOTS, f"d5_item{i}.jpg"), quality=88)
    # window glass: same cameras, D4 scene (opaque glass part) vs existing transmission material vs D5
    for name, before, mid, after, fr, title in (
            ("d5_window_glass.jpg", "probe_window_d4", "probe_window_glass_existing", "d5_final_window",
             (0.35, 0.25, 0.70, 0.65), "창 근접"),
            ("d5_cabin_glass.jpg", "probe_cabin_d4", "probe_cabin_glass_existing", "d5_final_cabin",
             (0.40, 0.35, 0.80, 0.65), "오두막 창")):
        cells = [(crop(lit(before), fr), f"{title} · D4"), (crop(lit(mid), fr), f"{title} · 기존 투과 재질만"),
                 (crop(lit(after), fr), f"{title} · D5 (SSR·반사 차폐)")]
        sheet_of(cells, f).save(os.path.join(SHOTS, name), quality=88)
    # local fog: lake / forest angles D4 | D5, smoke crop from the review angle
    for name, prev_name, cur_name, fr, title in (
            ("d5_fog_lake.jpg", "d4_final_lake_1080p.jpg", "d5_final_lake", (0, 0, 1, 1), "호수·먼 기슭 안개"),
            ("d5_fog_forest.jpg", "d4_final_forest_1080p.jpg", "d5_final_forest", (0, 0, 1, 1), "숲 바닥 안개"),
            ("d5_smoke.jpg", "d4_final_close_1080p.jpg", "d5_final_close", (0.66, 0.12, 0.90, 0.40), "굴뚝 연기")):
        a = Image.open(os.path.join(SHOTS, prev_name)).convert("RGB")
        cells = [(crop(a, fr), f"{title} · D4 (이전)"), (crop(lit(cur_name), fr), f"{title} · D5 (이번)")]
        sheet_of(cells, f).save(os.path.join(SHOTS, name), quality=88)
    for n in ("close", "player", "lake", "overview", "forest", "cabin", "window"):
        lit(f"d5_final_{n}").save(os.path.join(SHOTS, f"d5_final_{n}_1080p.jpg"), quality=88)
    walk = os.path.join(OUT, "window_walk_d5")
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
        sheet.save(os.path.join(SHOTS, "d5_window_wasd.jpg"), quality=85)


if __name__ == "__main__":
    main()
