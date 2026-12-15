# Document images for LOG_D7 (documentation only: crops and side-by-side of captured frames, no scene data).
#   python -P docs/experiments/perf_budget/tools/make_shots_d7.py
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "out")
SHOTS = os.path.join(HERE, "..", "..", "prompt_to_scene", "shots")


def pair(a, b, labels, box=None, width=1600):
    ia, ib = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    if box:
        ia, ib = ia.crop(box), ib.crop(box)
    w, h = ia.size
    sheet = Image.new("RGB", (w * 2 + 8, h + 28), (20, 20, 20))
    sheet.paste(ia, (0, 28))
    sheet.paste(ib, (w + 8, 28))
    d = ImageDraw.Draw(sheet)
    d.text((8, 8), labels[0], fill=(255, 255, 255))
    d.text((w + 16, 8), labels[1], fill=(255, 255, 255))
    s = width / sheet.size[0]
    return sheet.resize((width, int(sheet.size[1] * s)), Image.LANCZOS)


def main():
    lab = ("D5 (16.6 ms)", "D7 (11.0 ms)")
    for cam in ("review_cam", "player"):
        a = os.path.join(OUT, f"nw_ref_{cam}", "lit.png")
        b = os.path.join(OUT, f"d7_{cam}", "lit.png")
        pair(a, b, lab).save(os.path.join(SHOTS, f"d7_{cam}_compare.jpg"), quality=90)
    a = os.path.join(OUT, "nw_ref_review_cam", "lit.png")
    b = os.path.join(OUT, "d7_review_cam", "lit.png")
    pair(a, b, lab, box=(560, 560, 1460, 1080)).save(os.path.join(SHOTS, "d7_understory_crop.jpg"), quality=92)


if __name__ == "__main__":
    main()
