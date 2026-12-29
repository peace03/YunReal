"""Hand marked outlines -> outlines snapped to the picture (colour and normal map edges) by dynamic programming along their own normals. Local data only.
python -I contour_snap.py <work> <marks json> <out json> [check picture]
marks: {view: {"image": .png, "normals": .npy, "lines": {name: {"p": [[x, y] ..] , "r": search px, "stiff": cost of a side step, "along": px of edge averaging along the line, "skip": [[y0, y1] ..]}}}}, points run so that the outside lies to the left of the direction of travel (image y down)"""
import json, sys
import numpy as np
from PIL import Image, ImageDraw
from scipy.interpolate import PchipInterpolator, splev, splprep
from scipy.ndimage import gaussian_filter, gaussian_filter1d, map_coordinates

W, MJ, OUT = sys.argv[1:4]; M = json.load(open(MJ)); res = {}; pics = []
for view, m in M.items():
    a = np.asarray(Image.open(W + "/" + m["image"]).convert("RGB")).astype("f8"); n = np.load(W + "/" + m["normals"])[..., :3]; F = np.concatenate([a / 45.0, n * 1.6], -1); F = np.stack([gaussian_filter(F[..., k], 0.6) for k in range(6)], -1); res[view] = {}; im = Image.open(W + "/" + m["image"]).convert("RGB"); S = 3; im = im.resize((im.width * S, im.height * S), 3); d = ImageDraw.Draw(im)
    for name, l in m["lines"].items():
        p = np.array(l["p"], float); tck, u = splprep(p.T, s=len(p) * 0.3, k=3); L = np.linalg.norm(np.diff(np.stack(splev(np.linspace(0, 1, 400), tck), 1), axis=0), axis=1).sum(); q = np.stack(splev(np.linspace(0, 1, int(L)), tck), 1); t = np.gradient(q, axis=0); t /= np.linalg.norm(t, axis=1)[:, None]; nn = np.stack([t[:, 1], -t[:, 0]], 1); r = l.get("r", 6); off = np.arange(-r, r + 0.01, 0.25)
        P = q[:, None] + nn[:, None] * off[None, :, None]; s = lambda o: np.stack([map_coordinates(F[..., k], [P[..., 1] + nn[:, None, 1] * o, P[..., 0] + nn[:, None, 0] * o], order=1, mode="nearest") for k in range(6)], -1); e = np.linalg.norm(s(1.0) - s(-1.0), axis=2); e = gaussian_filter1d(e, 1.5, axis=0); c = -np.minimum(gaussian_filter1d(e, l.get("along", 0.1), axis=0), 2.0) + 0.02 * (off / r) ** 2
        K = 3; D = c.copy(); B = np.zeros(c.shape, int)  # dynamic programming: at most K steps sideways per pixel
        for i in range(1, len(c)):
            o = np.stack([np.r_[np.full(max(k, 0), 9e9), D[i - 1][max(-k, 0):len(off) - max(k, 0)], np.full(max(-k, 0), 9e9)] + l.get("stiff", 0.06) * k * k for k in range(-K, K + 1)]); j = o.argmin(0); D[i] += o[j, np.arange(len(off))]; B[i] = np.arange(len(off)) - (j - K)
        j = [int(D[-1].argmin())]
        for i in range(len(c) - 1, 0, -1): j.append(int(B[i][j[-1]]))
        z = gaussian_filter1d(off[np.array(j[::-1])], 1.2); x = q + nn * z[:, None]; t = np.gradient(gaussian_filter1d(x, 1.5, axis=0), axis=0); t /= np.linalg.norm(t, axis=1)[:, None]; nn = np.stack([t[:, 1], -t[:, 0]], 1); ok = np.ones(len(x), bool)
        for y0, y1 in l.get("skip", []): ok &= (x[:, 1] < y0) | (x[:, 1] > y1)
        res[view][name] = dict(p=x[ok].round(3).tolist(), n=nn[ok].round(4).tolist(), e=e[np.arange(len(e)), j[::-1]][ok].round(2).tolist()); d.line([tuple(v * S + S / 2) for v in q], fill=(60, 60, 255)); [d.ellipse([*(v * S + S / 2 - 1.5), *(v * S + S / 2 + 1.5)], fill=(0, 255, 0) if k else (255, 160, 0)) for v, k in zip(x, ok)]; print(view, name, len(x), "edge median %.2f, moved px %.1f" % (np.median(e[np.arange(len(e)), j[::-1]]), np.abs(z).mean()))
    pics.append(im)
json.dump(res, open(OUT, "w"))
if len(sys.argv) > 4: s = Image.new("RGB", (sum(p.width for p in pics), pics[0].height)); x = 0; [(s.paste(p, (sum(q.width for q in pics[:i]), 0))) for i, p in enumerate(pics)]; s.save(sys.argv[4])
