"""Trial: colour of a picture projected through the matched camera onto the head, with its light taken out. Local use only, the result
contains picture data. Light = second order spherical harmonics of the normals per channel, fitted to the skin that is seen well.
python -I project_tex.py <work> <in> <out> <camera json> <picture> [raw|soft]   -> a_photo = colour ratio / 2 (0.5 = unchanged)
soft: only what is wider than about 3 mm survives, mirrored halves averaged, so single marks of the pictured face do not carry over."""
import json, sys
import numpy as np
from PIL import Image
from scipy import sparse
from scipy.ndimage import map_coordinates
from scipy.spatial import cKDTree

W, IN, OUT, CAM, PIC = sys.argv[1:6]; MODE = sys.argv[6] if len(sys.argv) > 6 else "soft"; z = dict(np.load("%s/%s.npz" % (W, IN))); v = z["v"].astype("f8"); f = z["f"]; c = json.load(open(CAM)); N = len(v); L = z["lm"]
sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
im = np.asarray(Image.open(PIC).convert("RGB")).astype("f8") / 255; im = np.where(im <= 0.04045, im / 12.92, ((im + 0.055) / 1.055) ** 2.4)
t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); n = np.zeros_like(v)
for k in range(3): np.add.at(n, t[:, k], fn)
n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12); R, T = np.array(c["R"]), np.array(c["t"]); p = v @ R.T + T; uv = p[:, :2] / p[:, 2:] * c["f"] + [c["cx"], c["cy"]]; eye = -R.T @ T; view = eye - v; view /= np.linalg.norm(view, axis=1)[:, None]; face = (n * view).sum(1)
# seen: not behind another part (depth buffer of the vertices, 3 px cells)
g = np.floor(uv / 3).astype(int); inb = (uv >= 2).all(1) & (uv[:, 0] < c["w"] - 3) & (uv[:, 1] < c["h"] - 3) & (face > 0.15); zb = np.full((400, 400), 9.0); np.minimum.at(zb, (g[inb, 1], g[inb, 0]), p[inb, 2]); seen = inb.copy(); seen[inb] = p[inb, 2] < zb[g[inb, 1], g[inb, 0]] + 0.006
rgb = np.stack([map_coordinates(im[..., k], [uv[:, 1] * im.shape[0] / c["h"], uv[:, 0] * im.shape[1] / c["w"]], order=1, mode="nearest") for k in range(3)], 1)
ed = np.min([np.linalg.norm(v - e[:3], axis=1) for e in z["eye"]], 0); m = sm(0.25, 0.55, face) * seen * (1 - np.clip(z["a_lip"] * 2, 0, 1)) * (z["a_inner"] < 0.05) * sm(0.0175, 0.022, ed) * sm(0.018, 0.012, v[:, 1]) * sm(L[57][1] - 0.004, L[57][1] + 0.012, v[:, 1]) * sm(0.003, 0.012, cKDTree(L[48:60]).query(v)[0])
x, y, q = n.T; B = np.stack([x * 0 + 1, x, y, q, x * y, x * q, y * q, x * x - y * y, 3 * q * q - 1], 1); w = m.copy()
for _ in range(8):  # robust: marks, shine and hair do not count as light
    A = B * w[:, None]; co = np.linalg.solve(A.T @ B + 1e-2 * w.sum() * np.diag([0] + [1] * 8), A.T @ rgb); fit = np.maximum(B @ co, 0.02); r = np.log(np.maximum(rgb, 1e-3) / fit).mean(1); w = m / (1 + (r / 0.12) ** 2)
ratio = np.clip(np.maximum(rgb, 1e-3) / fit, 0.4, 1.9); ratio /= np.exp((np.log(ratio) * m[:, None]).sum(0) / m.sum())
if MODE == "soft":
    e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]); A = sparse.csr_matrix((np.ones(2 * len(e)), (np.r_[e[:, 0], e[:, 1]], np.r_[e[:, 1], e[:, 0]])), (N, N)); A.data[:] = 1; A = sparse.diags(1 / np.maximum(np.asarray(A.sum(1)).ravel(), 1)) @ A
    a, b = np.log(ratio) * m[:, None], m[:, None].copy()
    for _ in range(45): a, b = 0.5 * a + 0.5 * (A @ a), 0.5 * b + 0.5 * (A @ b)
    lo = a / np.maximum(b, 1e-3); j = cKDTree(v).query(v * [-1, 1, 1], workers=-1)[1]; wa, wb = b, b[j]; lo = (lo * wa + lo[j] * wb) / np.maximum(wa + wb, 1e-3); m = np.maximum(m, m[j]); ratio = np.exp(lo)
ratio = 1 + (ratio - 1) * m[:, None]; z["a_photo"] = np.c_[ratio / 2, np.ones(N)].astype("f4"); np.savez("%s/%s.npz" % (W, OUT), **z); s = m > 0.5
print(OUT, MODE, "light explains %.0f %% of the brightness variance;" % (100 * (1 - np.var(np.log(np.maximum(rgb[s], 1e-3) / fit[s]).mean(1)) / np.var(np.log(np.maximum(rgb[s], 1e-3)).mean(1)))), "ratio 5..95 %:", np.quantile(ratio[s], [0.05, 0.95], axis=0).round(2).tolist())
