"""UVs of the subdivided GNM head and a tiling micro relief. python -I maps.py <work> <source npz> <head npz> <map dir>
The head was subdivided twice by sculpt.subdivide (children of all first corners, then second ...): the UVs follow the same order."""
import sys
import numpy as np
from PIL import Image
from scipy.spatial import cKDTree

WORK, SRC, HEAD, OUT = sys.argv[1:5]
s, h = np.load(WORK + "/" + SRC + ".npz"), np.load(WORK + "/" + HEAD + ".npz"); f, uv = s["f"], s["uv"].astype("f8").copy()
tri = f[:, 3] < 0; uv = uv[:, :4] if uv.shape[1] >= 4 else np.concatenate([uv, uv[:, :1]], 1)
for _ in range(2):
    m3 = tri[:, None]; mid = [np.where(m3 & (k == 2), 0.5 * (uv[:, 2] + uv[:, 0]), 0.5 * (uv[:, k] + uv[:, (k + 1) % 4])) for k in range(4)]
    cen = np.where(m3, uv[:, :3].mean(1), uv.mean(1)); out = []
    for k in range(4):
        ok = ~tri if k == 3 else np.ones(len(uv), bool); prev = np.where(m3 & (k == 0), mid[2], mid[k - 1]); out.append(np.stack([uv[:, k], mid[k], cen, prev], 1)[ok])
    uv = np.concatenate(out); tri = np.zeros(len(uv), bool)
v, q = h["v"].astype("f8"), h["f"]; assert len(q) == len(uv), (len(q), len(uv))
P, U = v[q], uv; ap = 0.5 * np.linalg.norm(np.cross(P[:, 2] - P[:, 0], P[:, 3] - P[:, 1]), axis=1); d1, d2 = U[:, 2] - U[:, 0], U[:, 3] - U[:, 1]; au = 0.5 * np.abs(d1[:, 0] * d2[:, 1] - d1[:, 1] * d2[:, 0])
face = (P[:, :, 2].mean(1) > 0) & (P[:, :, 1].mean(1) > -0.1) & (h["a_inner"][q].mean(1) < 0.05) & (au > 0)
mm = 1000 * np.sqrt(np.median(ap[face] / au[face])); print("uv range", U.min((0, 1)).round(3), U.max((0, 1)).round(3), "one uv unit = %.0f mm on the face, 4096 px -> %.3f mm per texel" % (mm, mm / 4096))
np.savez(WORK + "/" + HEAD + "_uv.npz", uv=uv.astype("f4"), mm=mm)
# ---- tile: 12 mm, 512 px, periodic: skin cells (furrows) and pores, height in micrometres
N, S = 512, 12.0; rng = np.random.default_rng(3); g = (np.arange(N) + 0.5) * S / N; X = np.stack(np.meshgrid(g, g), -1).reshape(-1, 2)
wob = sum(a * np.sin(2 * np.pi * (X @ np.array(k)) / S + p)[:, None] * np.array(w) for a, k, p, w in ((0.05, (3, 5), 1.0, (1, 0.4)), (0.05, (-7, 4), 2.1, (0.3, 1)), (0.03, (11, -9), 0.4, (1, -1)))); Y = (X + wob) % S


def pts(cell):  # jittered grid
    n = int(round(S / cell)); a = np.stack(np.meshgrid(np.arange(n), np.arange(n)), -1).reshape(-1, 2); return ((a + rng.uniform(0.05, 0.95, a.shape)) * S / n) % S


sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1)); H = np.zeros(N * N)
for cell, amp in ((0.62, 26.0), (0.30, 12.0)): d, _ = cKDTree(pts(cell), boxsize=S).query(Y, k=2); H += amp * sm(0.0, 0.16 * cell, d[:, 1] - d[:, 0])
c = pts(1.0); r = rng.uniform(0.09, 0.21, len(c)); d, i = cKDTree(c, boxsize=S).query(Y); H -= 70 * sm(r[i], 0.25 * r[i], d) * rng.uniform(0.3, 1, len(c))[i]
H = H.reshape(N, N); px = 1000 * S / N; gx = (np.roll(H, -1, 1) - np.roll(H, 1, 1)) / (2 * px); gy = (np.roll(H, -1, 0) - np.roll(H, 1, 0)) / (2 * px)
n = np.stack([-gx, gy, np.ones_like(gx)], -1); n /= np.linalg.norm(n, axis=-1, keepdims=True); Image.fromarray(((n * 0.5 + 0.5) * 255).round().astype("u1")).save(OUT + "/skin_micro_normal.png", optimize=True)
seam = np.abs(H[:, 0] - H[:, -1]).mean() / np.abs(np.diff(H, axis=1)).mean(); print("micro tile 12 mm, height range %.0f um, seam step / inner step %.2f" % (np.ptp(H), seam))
