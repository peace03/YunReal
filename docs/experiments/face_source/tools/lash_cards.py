"""Eyelash alpha cards from the lash strands: each card follows one tuft, its cell of the atlas holds exactly that tuft.
python -I cards.py <work> <head> <map dir>  -> <head>_cards.npz, lash_cards.png (RGBA)"""
import sys
import numpy as np
from PIL import Image, ImageDraw

W, H, OUT = sys.argv[1:4]; z = np.load(W + "/" + H + ".npz"); n = int(z["n_lash"]); h, r = z["hair"][:n].astype("f8"), z["hair_r"][:n]
CW, CH, SS, COLS = 128, 256, 4, 16; unit = lambda a: a / np.linalg.norm(a)
side = np.sign(h[:, 0, 0]); group, tufts = [], []
for s in (1, -1):
    ids = np.where(side == s)[0]; up = h[ids, -1, 1] - h[ids, 0, 1]; eye_y = np.median(h[ids, 0, 1])
    start = ids[0]; upper = ids[ids < start + 105]; lower = ids[ids >= start + 105]
    for part, size in ((upper, 7), (lower, 6)):
        part = part[np.argsort(h[part, 0, 0])]; tufts += [part[i:i + size] for i in range(0, len(part), size)]
rows = -(-len(tufts) // COLS); atlas = Image.new("L", (COLS * CW, rows * CH), 0); V, F, U = [], [], []
for c, t in enumerate(tufts):
    p = h[t]; mid = p.mean(0); a = unit(p[-1, 0] - p[0, 0]) if len(t) > 1 else np.array([1.0, 0, 0]); x = ((p - mid) * a).sum(2); half = np.abs(x).max(0) + 0.00025  # width of the card at each of the 8 steps
    cell = Image.new("L", (CW * SS, CH * SS), 0); d = ImageDraw.Draw(cell)
    for k in range(len(t)):
        u = np.linspace(0, 7, 57); xx = np.interp(u, range(8), x[k]) / np.interp(u, range(8), half); px = (xx * 0.5 + 0.5) * CW * SS; py = (1 - u / 7) * (CH * SS - 1); wd = np.interp(u, range(8), r[t[k]]) / np.interp(u, range(8), half) * CW * SS
        for i in range(56): d.line([px[i], py[i], px[i + 1], py[i + 1]], fill=255, width=max(1, int(round(wd[i]))))
    cx, cy = c % COLS, c // COLS; atlas.paste(cell.resize((CW, CH), Image.LANCZOS), (cx * CW, cy * CH)); b = len(V) * 16
    V.append(np.stack([mid - a * half[:, None], mid + a * half[:, None]], 1).reshape(-1, 3)); F.append([[b + 2 * i, b + 2 * i + 1, b + 2 * i + 3, b + 2 * i + 2] for i in range(7)])
    g = np.linspace(0, 1, 8); U.append(np.stack([np.stack([np.full(8, (cx + q) / COLS), 1 - (cy + 1 - g) / rows], 1) for q in (0.0, 1.0)], 1).reshape(-1, 2))
a = np.asarray(atlas); Image.fromarray(np.dstack([np.full_like(a, 22), np.full_like(a, 16), np.full_like(a, 14), a])).save(OUT + "/lash_cards.png", optimize=True)
np.savez(W + "/" + H + "_cards.npz", v=np.concatenate(V), f=np.concatenate(F), uv=np.concatenate(U)); print(len(tufts), "cards", 14 * len(tufts), "triangles, atlas", atlas.size)
