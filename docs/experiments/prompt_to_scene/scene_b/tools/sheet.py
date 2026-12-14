# 2x2 contact sheet: python sheet.py out.jpg a b c d (each scaled to 960x540, 4:3 concept letterboxed)
import sys
from PIL import Image
out, paths = sys.argv[1], sys.argv[2:]
W, H = 960, 540
cols = 2
rows = (len(paths) + 1) // 2
sheet = Image.new("RGB", (W * cols, H * rows), (20, 20, 20))
for i, p in enumerate(paths):
    im = Image.open(p).convert("RGB")
    im.thumbnail((W, H))
    sheet.paste(im, ((i % cols) * W + (W - im.size[0]) // 2, (i // cols) * H + (H - im.size[1]) // 2))
sheet.save(out, quality=88)
