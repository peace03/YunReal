# Documentation images only (not part of the scene): comparison sheets for LOG_D10.md.
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d10.py <capture_dir>
# <capture_dir> holds <set>/<view>/lit.png captures (wind off, one process per view):
#   d9/, d10/          review_cam, player, lake, cabin (scene as shipped)
#   d9_bare/, d10_bare/ rocks_e, rock, pathlow (FoliageField + GrassField removed: ground diagnostics)
#   d10_rain/          pathlow, path (bare, puddle coverage 0.5, wetness 0.7, rain 1)
import os
import sys
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
SHOTS = os.path.join(BASE, "shots")
VIEWS = [("review_cam", "리뷰 앵글"), ("player", "플레이어 시점"), ("lake", "호수"), ("cabin", "오두막")]


def font(size):
    for f in ("malgunbd.ttf", "malgun.ttf"):
        try:
            return ImageFont.truetype(f, size)
        except OSError:
            pass
    return ImageFont.load_default()


def fit(img, cw, ch):
    s = min(cw / img.width, ch / img.height)
    return img.resize((max(1, int(img.width * s)), max(1, int(img.height * s))), Image.LANCZOS)


def sheet_of(cells, f, cw, ch):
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

    def lit(s, view):
        return Image.open(os.path.join(cap, s, view, "lit.png")).convert("RGB")

    f = font(24)
    for view, title in VIEWS:
        cells = [(lit("d9", view), f"{title} · D9"), (lit("d10", view), f"{title} · D10")]
        sheet_of(cells, f, 960, 540).save(os.path.join(SHOTS, f"d10_{view}_compare.jpg"), quality=85)
    # Ground diagnostics (vegetation removed): rock bases, puddle by the rock, gravel path.
    crop = (80, 440, 1040, 840)  # left rock base of rocks_e
    cells = [(lit("d9_bare", "rocks_e").crop(crop), "바위 밑동 · D9"),
             (lit("d10_bare", "rocks_e").crop(crop), "바위 밑동 · D10 (지형 혼합)")]
    sheet_of(cells, f, 960, 400).save(os.path.join(SHOTS, "d10_rock_blend_crop.jpg"), quality=88)
    cells = [(lit("d9_bare", "rock"), "바위·통나무 · D9"), (lit("d10_bare", "rock"), "바위·통나무 · D10 (젖음·웅덩이)")]
    sheet_of(cells, f, 960, 540).save(os.path.join(SHOTS, "d10_rock_puddle_compare.jpg"), quality=85)
    cells = [(lit("d9_bare", "pathlow"), "자갈길 · D9"), (lit("d10_bare", "pathlow"), "자갈길 · D10 (POM+PDO)"),
             (lit("d10_rain", "pathlow"), "자갈길 · D10 비 변형")]
    sheet_of(cells, f, 640, 360).save(os.path.join(SHOTS, "d10_path_compare.jpg"), quality=85)
    lit("d10", "review_cam").save(os.path.join(SHOTS, "d10_final_close_1080p.jpg"), quality=88)
    lit("d10_bare", "pathlow").save(os.path.join(SHOTS, "d10_path_pom_1080p.jpg"), quality=88)
    lit("d10_rain", "path").crop((300, 300, 1260, 840)).save(os.path.join(SHOTS, "d10_rain_ripples_crop.jpg"), quality=90)


if __name__ == "__main__":
    main()
