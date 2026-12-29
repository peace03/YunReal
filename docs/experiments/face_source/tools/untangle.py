"""Removes self-intersections and turned-over faces of a finished head: only the folded places and a few rings around them are relaxed, everything else keeps its exact position.
What is smoothed is the way from the model's own clean mean head to this one, not the surface: narrow pockets (corners of the eyes, behind the ears, lips) keep their depth.
Lids stay off the eyeball. blender -b --factory-startup --disable-autoexec -P untangle.py -- <face_source> <work> <gnm npz> <in> <out> [options json]"""
import json, os, sys
import numpy as np
from mathutils.bvhtree import BVHTree

SRC, W, GNM, IN, OUT, *A = sys.argv[sys.argv.index("--") + 1:]; P = {"sub": 2, "its": 48, "rings": 3, "steps": 8, "gap": 0.25, "add": 0.5, "keep": 0.9, "near": 5.0}
if A: P.update(json.loads(A[0]) if A[0].startswith("{") else json.load(open(A[0])))
z = dict(np.load("%s/%s.npz" % (W, IN))); v = z["v"].astype("f8") * 1000; v0 = v.copy(); f = z["f"]; t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); N = len(v); q = f[f[:, 3] >= 0]
src = open(os.path.dirname(os.path.abspath(__file__)) + "/sculpt.py", encoding="utf8").read(); a = src.index("def subdivide"); ns = {"np": np}; exec(src[a:src.index("\n\n\n", a)], ns)
g = np.load("%s/%s.npz" % (W, GNM)); b = np.load(SRC + "/gnm/gnm_head.npz", allow_pickle=True)["template_vertex_positions"].astype("f8")[g["used"]]; k = g["f"]
for _ in range(0 if P.get("base") else P["sub"]): b, k, _a = ns["subdivide"](b, k, {})
if P.get("base"): b = np.load("%s/%s.npz" % (W, P["base"]))["v"].astype("f8") * 1000  # for a pose: the clean head at rest instead of the mean head
assert len(b) == N; c0, c1 = b.mean(0), v.mean(0); U, S, Vt = np.linalg.svd((b - c0).T @ (v - c1)); b = (b - c0) @ (U @ Vt) * (S.sum() / ((b - c0) ** 2).sum()) + c1
E = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]]]), 1), axis=0); deg = np.bincount(E.ravel(), minlength=N); inner = z["a_inner"] > 0.02; eyes = z["eye"].astype("f8") * 1000
rim = np.zeros(N, bool); eb = np.sort(np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]]), 1); u, c = np.unique(eb, axis=0, return_counts=True); rim[u[c == 1]] = True  # open borders do not move


def spread(x):  # largest value among the neighbours
    y = x.copy(); np.maximum.at(y, E[:, 0], x[E[:, 1]]); np.maximum.at(y, E[:, 1], x[E[:, 0]]); return y


def bad(v, sel):
    s = t[sel]; w = v[s]; fn = np.cross(w[:, 1] - w[:, 0], w[:, 2] - w[:, 0]); n = np.stack([sum(np.bincount(s[:, k], fn[:, a], N) for k in range(3)) for a in range(3)], 1); n /= np.maximum(np.linalg.norm(n, axis=1), 1e-12)[:, None]; flip = (fn * n[s].sum(1)).sum(1) < 0
    ids, inv = np.unique(s, return_inverse=True); b = BVHTree.FromPolygons(v[ids].tolist(), inv.reshape(s.shape).tolist(), epsilon=0.0); p = np.array(b.overlap(b), int).reshape(-1, 2); p = p[p[:, 0] < p[:, 1]]; share = (s[p[:, 0]][:, :, None] == s[p[:, 1]][:, None, :]).any((1, 2)) if len(p) else np.zeros(0, bool); x = np.zeros(len(s), bool); x[p[~share].ravel()] = True; return x, flip


sel = np.arange(len(t)); w = np.zeros(N); best = None
for it in range(P["its"]):
    if it % 12 == 0: sel = np.arange(len(t))
    x, fl = bad(v, sel); score = int(x.sum() + fl.sum())
    if it % 12 == 0 or score == 0: print(it, "crossing", int(x.sum()), "flipped", int(fl.sum()), "moved mm max %.2f" % np.linalg.norm(v - v0, axis=1).max(), "vertices moved", int((np.abs(v - v0).max(1) > 1e-4).sum()), flush=True)
    if len(sel) == len(t):
        if best is None or score < best[0]: best = (score, v.copy())
        if score == 0: break
    elif score == 0: sel = np.arange(len(t)); continue
    m = np.zeros(N); m[t[sel[x | fl]]] = 1.0
    for k in range(P["rings"]): m = np.maximum(m, spread(m) - 1.0 / (P["rings"] + 1))
    w = np.minimum(1.0, P["keep"] * w + P["add"] * m); w[rim] = 0
    D = v - b
    for _ in range(P["steps"]):
        a = np.stack([np.bincount(E[:, 0], D[E[:, 1], k], N) + np.bincount(E[:, 1], D[E[:, 0], k], N) for k in range(3)], 1) / np.maximum(deg, 1)[:, None]; D += (0.6 * w)[:, None] * (a - D)
    v = b + D
    for e in eyes:  # same order preserving squeeze as sculpt.py
        d = v - e[:3]; r = np.linalg.norm(d, axis=1); k = (w > 0) & ~inner & (d[:, 2] > 0) & (r < e[3] + P["gap"]); x = r[k] - e[3]; lo = P["gap"] * 0.35; v[k] = e[:3] + d[k] / r[k, None] * (e[3] + lo + (P["gap"] - lo) * np.exp((x - P["gap"]) / (P["gap"] - lo)))[:, None]
    if len(sel) == len(t): hot = np.where(w > 0)[0]; hot = np.unique(E[np.isin(E, hot).any(1)]); sel = np.where(np.isin(t, hot).any(1))[0]
x, fl = bad(v, np.arange(len(t)))
if x.sum() + fl.sum() > best[0]: v = best[1]
mv = np.linalg.norm(v - v0, axis=1); print("left", best[0], "outside moved mm max %.2f, 99%% of moved %.2f" % (mv[~inner].max(), np.percentile(mv[(mv > 1e-3) & ~inner], 99) if ((mv > 1e-3) & ~inner).any() else 0), "lining max %.2f" % mv[inner].max())
z["v"] = np.where((mv > 1e-4)[:, None], v / 1000, z["v"]).astype("f4"); np.savez("%s/%s.npz" % (W, OUT), **z)
