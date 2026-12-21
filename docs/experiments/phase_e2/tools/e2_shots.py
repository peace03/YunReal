# Item 212 (Phase E2): PPM frames from the garment bench (YR_E2_SHOTS) -> labeled XPBD | ThreadFit JPG sheets.
#   python -P docs/experiments/phase_e2/tools/e2_shots.py <ppm dir>
# Writes docs/experiments/phase_e2/shots/e2_garment_<scenario>_t<sec>.jpg and copies them to
# %LOCALAPPDATA%/YunReal/phase_e2_shots (owner review copy).
import os
import re
import shutil
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SHOTS = os.path.join(os.path.dirname(HERE), "shots")
NAME = re.compile(r"e2_(.+)_(front|side)_(xpbd|threadfit)\.ppm$")


def main():
    src = sys.argv[1]
    tags = sorted({m.group(1) for m in map(NAME.match, os.listdir(src)) if m})
    os.makedirs(SHOTS, exist_ok=True)
    copy = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_e2_shots")
    os.makedirs(copy, exist_ok=True)
    for tag in tags:
        tiles = [(f"{solver} / {view}", Image.open(os.path.join(src, f"e2_{tag}_{view}_{solver}.ppm")).convert("RGB"))
                 for solver in ("xpbd", "threadfit") for view in ("front", "side")]
        w, h = tiles[0][1].size
        sheet = Image.new("RGB", (w * 4 + 30, h + 34), (20, 20, 20))
        dr = ImageDraw.Draw(sheet)
        dr.text((8, 6), f"{tag}  (blue = inner lining, orange = outer shell)", fill=(255, 255, 255))
        for i, (label, img) in enumerate(tiles):
            x = i * (w + 10)
            sheet.paste(img, (x, 34))
            dr.text((x + 6, 40), label, fill=(255, 255, 0))
        out = os.path.join(SHOTS, f"e2_garment_{tag}.jpg")
        sheet.save(out, quality=90)
        shutil.copy(out, os.path.join(copy, os.path.basename(out)))
        print(out)


if __name__ == "__main__":
    main()
