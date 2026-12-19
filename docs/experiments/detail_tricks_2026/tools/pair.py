# Side-by-side / stacked comparison sheets of captured `lit.png` images (documentation images).
#   python -P pair.py <out.jpg> <img_a> <img_b> [...] [--crop x0,y0,x1,y1] [--rows 1] [--scale 0.5] [--labels a,b]
import argparse

from PIL import Image, ImageDraw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("images", nargs="+")
    ap.add_argument("--crop", default="")
    ap.add_argument("--rows", type=int, default=1)
    ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--labels", default="")
    a = ap.parse_args()
    ims = [Image.open(p).convert("RGB") for p in a.images]
    if a.crop:
        box = tuple(int(v) for v in a.crop.split(","))
        ims = [im.crop(box) for im in ims]
    if a.scale != 1.0:
        ims = [im.resize((int(im.width * a.scale), int(im.height * a.scale)), Image.LANCZOS) for im in ims]
    labels = a.labels.split(",") if a.labels else []
    cols = (len(ims) + a.rows - 1) // a.rows
    w, h = ims[0].size
    sheet = Image.new("RGB", (cols * w + (cols - 1) * 4, a.rows * h + (a.rows - 1) * 4), (255, 255, 255))
    d = ImageDraw.Draw(sheet)
    for i, im in enumerate(ims):
        x, y = (i % cols) * (w + 4), (i // cols) * (h + 4)
        sheet.paste(im, (x, y))
        if i < len(labels):
            d.rectangle((x, y, x + 8 * len(labels[i]) + 8, y + 16), fill=(0, 0, 0))
            d.text((x + 4, y + 2), labels[i], fill=(255, 255, 255))
    sheet.save(a.out, quality=90)


if __name__ == "__main__":
    main()
