# Documentation images only (not part of the scene): comparison sheets for LOG_D9.md.
# Item sheets: concept | D8 (previous) | D9 from the concept angle (review_cam), cropped to the
# region the item is scored on. View sheets: D8 | D9 side by side (wind off, one process per view).
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d9.py <capture_dir>
# <capture_dir> holds <name>/lit.png captures: d8_<view>, d9_<view> for review_cam, player, lake,
# cabin, ground.
import os
import sys
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
SHOTS = os.path.join(BASE, "shots")
CONCEPT = os.path.join(BASE, "concept", "concept_cabin_dusk.jpg")

# item -> (title, concept crop, render crop) as fractions (x0, y0, x1, y1)
ITEMS = [
    (3, "3 식생", (0.00, 0.55, 0.60, 1.00), (0.00, 0.55, 0.60, 1.00)),
    (6, "6 접지", (0.20, 0.60, 0.80, 1.00), (0.20, 0.60, 0.80, 1.00)),
]
VIEWS = [("review_cam", "리뷰 앵글"), ("player", "플레이어 시점"), ("lake", "호수"), ("cabin", "오두막"),
         ("ground", "발밑(내려봄)")]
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
    prev, cur = lit("d8_review_cam"), lit("d9_review_cam")
    for i, title, cfr, rfr in ITEMS:
        cells = [(crop(concept, cfr), f"{title} · 시안"), (crop(prev, rfr), f"{title} · D8 (이전)"),
                 (crop(cur, rfr), f"{title} · D9 (이번)")]
        sheet_of(cells, f).save(os.path.join(SHOTS, f"d9_item{i}.jpg"), quality=88)
    for view, title in VIEWS:
        cells = [(lit(f"d8_{view}"), f"{title} · D8"), (lit(f"d9_{view}"), f"{title} · D9")]
        sheet_of(cells, f, 960, 540).save(os.path.join(SHOTS, f"d9_{view}_compare.jpg"), quality=85)
    lit("d9_review_cam").save(os.path.join(SHOTS, "d9_final_close_1080p.jpg"), quality=88)
    lit("d9_ground").save(os.path.join(SHOTS, "d9_ground_1080p.jpg"), quality=88)


if __name__ == "__main__":
    main()
