"""How much tissue lies behind every point of the skin: rays go in against the normal, their mean way out is stored per vertex (metres).
blender -b --factory-startup --disable-autoexec -P thickness.py -- <work> <name> [max mm]   -> adds a_thin (1 thin .. 0 thick) and thickness"""
import sys
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

W, N = sys.argv[sys.argv.index("--") + 1:][:2]; z = dict(np.load("%s/%s.npz" % (W, N))); v = z["v"].astype("f8"); f = z["f"]
t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); n = np.zeros_like(v)
for k in range(3): np.add.at(n, t[:, k], fn)
n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12); B = BVHTree.FromPolygons(v.tolist(), t.tolist(), all_triangles=True); rng = np.random.default_rng(1); far = 0.03
want = np.where((v[:, 2] > -0.11) & (v[:, 1] > -0.12) & (z["a_inner"] < 0.5))[0][::5]; d = np.full(len(v), np.nan)
for i in want:
    o = Vector(v[i] - n[i] * 2e-4); s = 0.0
    for e in rng.normal(0, 0.35, (4, 3)): h = B.ray_cast(o, Vector(e - n[i]).normalized(), far); s += h[3] if h[3] is not None else far
    d[i] = s / 4
# the vertices left out take the mean of their neighbours
e = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]); e = np.concatenate([e, e[:, ::-1]])
for it in range(20):
    k = np.isfinite(d[e[:, 1]]); s = np.bincount(e[k, 0], d[e[k, 1]], len(v)); c = np.bincount(e[k, 0], minlength=len(v)); m = np.where(c > 0, s / np.maximum(c, 1), np.nan); d = np.where(np.isfinite(d), np.where(np.isfinite(m), 0.4 * d + 0.6 * m, d), m)
d = np.where(np.isfinite(d), d, far); # the head has no nasal cavity behind the wings of the nose, so rays find no far wall there: about 3 mm at the wings, 7 mm at the tip, set by hand
G = lambda x, s: np.exp(-0.5 * (x / s) ** 2); L = z["lm"]; front = v[:, 2] > 0.004; ax = np.abs(v[:, 0]); wing = np.clip(1.25 * G(ax - 0.0168, 0.0034) * G(v[:, 1] - L[33][1] - 0.0035, 0.0052), 0, 1) * front; tip = 0.55 * G(ax, 0.006) * G(v[:, 1] - L[30][1], 0.005) * front
d = np.minimum(d, d + (0.003 - d) * wing); d = np.minimum(d, d + (0.007 - d) * tip); z["thickness"] = d.astype("f4"); x = np.clip((d - 0.0025) / 0.0095, 0, 1); z["a_thin"] = (1 - x * x * (3 - 2 * x)).astype("f4"); np.savez("%s/%s.npz" % (W, N), **z)
q = lambda m: round(float(np.median(d[m])) * 1e3, 1); print("THICK mm: nose wing", q(wing > 0.8), "ear rim", q((ax > 0.079) & (v[:, 1] < 0.02) & (v[:, 1] > -0.06)), "cheek", q(np.linalg.norm(v - [0.036, -0.03, 0.01], axis=1) < 0.01))
