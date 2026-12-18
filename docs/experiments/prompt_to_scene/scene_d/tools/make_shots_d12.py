# Documentation images only (not part of the scene): comparison sheets for LOG_D12.md.
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d12.py <capture_dir>
# <capture_dir> holds <set>/<view>/lit.png captures (one process per view, capture_views.py):
#   d11/, d12/            review_cam, player, lake, cabin (scenes as shipped, wind off)
#   d12_tr025/            player (PostProcessVolume.foliage_transmission 0.25)
import os
import sys
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
SHOTS = os.path.join(BASE, "shots")
CANOPY_CROP = (1000, 0, 1920, 620)  # back-lit alder and shrub leaves, upper right of the player view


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


def sheet_of(rows, f, cw, ch):
    """rows: [[(image, label)]] -> grid sheet with a label box per cell."""
    cols = max(len(r) for r in rows)
    sheet = Image.new("RGB", (cw * cols, ch * len(rows)), "black")
    g = ImageDraw.Draw(sheet)
    for j, row in enumerate(rows):
        for k, (img, text) in enumerate(row):
            c = fit(img, cw, ch)
            x0, y0 = k * cw, j * ch
            sheet.paste(c, (x0 + (cw - c.width) // 2, y0 + (ch - c.height) // 2))
            tw = g.textlength(text, font=f)
            g.rectangle((x0 + 8, y0 + 8, x0 + 20 + tw, y0 + 44), fill=(0, 0, 0))
            g.text((x0 + 14, y0 + 10), text, font=f, fill="white")
    return sheet


def lit(root, *parts):
    return Image.open(os.path.join(root, *parts, "lit.png")).convert("RGB")


def main():
    cap = sys.argv[1]
    os.makedirs(SHOTS, exist_ok=True)
    f = font(26)
    lit(cap, "d12", "player").save(os.path.join(SHOTS, "d12_player_1080p.jpg"), quality=90)
    sheet_of([[(lit(cap, "d11", "player"), "D11 (투과 보강 없음)"), (lit(cap, "d12", "player"), "D12 (foliage_transmission 0.4)")]],
             f, 960, 540).save(os.path.join(SHOTS, "d12_player_compare.jpg"), quality=90)
    sheet_of([[(lit(cap, "d11", "review_cam"), "D11"), (lit(cap, "d12", "review_cam"), "D12")]], f, 960, 540).save(
        os.path.join(SHOTS, "d12_review_cam_compare.jpg"), quality=90)
    crop = lambda img: img.crop(CANOPY_CROP)  # noqa: E731
    sheet_of([[(crop(lit(cap, "d11", "player")), "투과 0"), (crop(lit(cap, "d12_tr025", "player")), "0.25"),
               (crop(lit(cap, "d12", "player")), "0.4 (D12)")]], f, 640, 432).save(
        os.path.join(SHOTS, "d12_transmission_compare.jpg"), quality=90)
    return 0


if __name__ == "__main__":
    sys.exit(main())
