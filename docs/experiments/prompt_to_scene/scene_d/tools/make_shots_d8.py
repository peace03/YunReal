# Documentation images only (not part of the scene): comparison sheets for LOG_D8.md.
# Item sheets: concept | D7 (previous) | D8 from the concept angle (review_cam), cropped to the
# region the item is scored on. View sheets: D7 | D8 side by side (wind off, same process order).
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d8.py <capture_dir>
# <capture_dir> holds <name>/lit.png captures: d7_review_cam, d8_review_cam, d7_player, d8_player,
# d7_lake, d8_lake, d7_cabin, d8_cabin.
import os
import sys
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
SHOTS = os.path.join(BASE, "shots")
CONCEPT = os.path.join(BASE, "concept", "concept_cabin_dusk.jpg")

# item -> (title, concept crop, render crop) as fractions (x0, y0, x1, y1)
ITEMS = [
    (2, "2 재질 디테일", (0.30, 0.30, 0.95, 0.95), (0.50, 0.30, 1.00, 1.00)),
    (5, "5 대기", (0.20, 0.10, 0.70, 0.60), (0.30, 0.00, 0.85, 0.60)),
]
VIEWS = [("review_cam", "리뷰 앵글"), ("player", "플레이어 시점"), ("lake", "호수"), ("cabin", "오두막")]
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


def fit(img, cw, ch):
    s = min(cw / img.width, ch / img.height)
    return img.resize((max(1, int(img.width * s)), max(1, int(img.height * s))), Image.LANCZOS)


def sheet_of(cells, f, cw=CELL_W, ch=CELL_H):
    """cells: [(image, label)] -> one row sheet with a label box per cell."""
    sheet = Image.new("RGB", (cw * len(cells), ch), "black")
    g = ImageDraw.Draw(sheet)
    for k, (img, text) in enumerate(cells):
        c = fit(img, cw, ch)
        sheet.paste(c, (k * cw + (cw - c.width) // 2, (ch - c.height) // 2))
        tw = g.textlength(text, font=f)
        g.rectangle((k * cw + 8, 8, k * cw + 20 + tw, 44), fill=(0, 0, 0))
        g.text((k * cw + 14, 10), text, font=f, fill="white")
    return sheet


def main():
    cap = sys.argv[1]

    def lit(name):
        return Image.open(os.path.join(cap, name, "lit.png")).convert("RGB")

    f = font(24)
    concept = Image.open(CONCEPT).convert("RGB")
    prev, cur = lit("d7_review_cam"), lit("d8_review_cam")
    for i, title, cfr, rfr in ITEMS:
        cells = [(crop(concept, cfr), f"{title} · 시안"), (crop(prev, rfr), f"{title} · D7 (이전)"),
                 (crop(cur, rfr), f"{title} · D8 (이번)")]
        sheet_of(cells, f).save(os.path.join(SHOTS, f"d8_item{i}.jpg"), quality=88)
    for view, title in VIEWS:
        cells = [(lit(f"d7_{view}"), f"{title} · D7"), (lit(f"d8_{view}"), f"{title} · D8")]
        sheet_of(cells, f, 960, 540).save(os.path.join(SHOTS, f"d8_{view}_compare.jpg"), quality=85)
    lit("d8_review_cam").save(os.path.join(SHOTS, "d8_final_close_1080p.jpg"), quality=88)


if __name__ == "__main__":
    main()
