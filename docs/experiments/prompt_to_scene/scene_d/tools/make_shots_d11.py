# Documentation images only (not part of the scene): waterfall shots and comparison sheets for LOG_D11.md.
#   python -P docs/experiments/prompt_to_scene/scene_d/tools/make_shots_d11.py <capture_dir> <ocean_dir>
# <capture_dir> holds <set>/<view>/lit.png captures (wind off, one process per view, capture_views.py):
#   d10/, d11/            review_cam, player, lake, cabin (scenes as shipped)
#   d11/                  falls, falls_side (waterfall views, --view-json)
#   d11_stretch0/         falls (Waterfall.stretch 0: no gravity stretch)
#   d11_nomist/           falls (falls_mist VfxEffect off)
# <ocean_dir> holds docs/experiments/fft_ocean/steps/capture_b3.json captures (base_high, persist_high,
# wc13_persist_high).
import os
import sys
from PIL import Image, ImageDraw, ImageFont

BASE = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))  # docs/experiments/prompt_to_scene
SHOTS = os.path.join(BASE, "shots")
FALLS_CROP = (640, 260, 1360, 820)  # sheet, plunge pool and mist in the 1080p falls view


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


def lit(root, *parts):
    return Image.open(os.path.join(root, *parts, "lit.png")).convert("RGB")


def main():
    cap, ocean = sys.argv[1], sys.argv[2]
    os.makedirs(SHOTS, exist_ok=True)
    f = font(26)
    lit(cap, "d11", "falls").save(os.path.join(SHOTS, "d11_falls_1080p.jpg"), quality=90)
    lit(cap, "d11", "falls_side").save(os.path.join(SHOTS, "d11_falls_side_1080p.jpg"), quality=90)
    crop = lambda img: img.crop(FALLS_CROP)  # noqa: E731
    sheet_of([(crop(lit(cap, "d11_stretch0", "falls")), "stretch 0 (늘임 없음)"),
              (crop(lit(cap, "d11", "falls")), "stretch 1 (중력 가속)")], f, 720, 560).save(
        os.path.join(SHOTS, "d11_falls_stretch_compare.jpg"), quality=90)
    sheet_of([(crop(lit(cap, "d11_nomist", "falls")), "물보라 끔"),
              (crop(lit(cap, "d11", "falls")), "물보라 켬 (플립북 카드 + 물방울)")], f, 720, 560).save(
        os.path.join(SHOTS, "d11_falls_mist_compare.jpg"), quality=90)
    sheet_of([(lit(cap, "d10", "review_cam"), "D10"), (lit(cap, "d11", "review_cam"), "D11")], f, 960, 540).save(
        os.path.join(SHOTS, "d11_review_cam_compare.jpg"), quality=88)
    sheet_of([(lit(ocean, "base_high"), "FFT 바다 (이전)"), (lit(ocean, "persist_high"), "포말 지속 5 s"),
              (lit(ocean, "wc13_persist_high"), "13 m/s + 바람 흰 물결 + 지속")], f, 640, 360).save(
        os.path.join(SHOTS, "d11_ocean_foam_compare.jpg"), quality=88)


if __name__ == "__main__":
    main()
