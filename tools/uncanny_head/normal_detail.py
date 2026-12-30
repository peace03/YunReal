"""Fine relief from the normal maps: one height per vertex along the normal of the subdivided head, solved so that the slopes follow the maps where they differ from the smooth fit
at a scale below <band> mm. Wide shape stays as the outlines made it. Lids, the mouth slit and hair are left out.
python -I normal_detail.py <work> <in> <out> <cam prefix, files cam_<prefix>_s_<view>.json> <views json> [options json]"""
import json, os, sys
import numpy as np
from scipy import sparse
from scipy.ndimage import binary_dilation, gaussian_filter, map_coordinates
from scipy.sparse.linalg import splu
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gnm_vertex_fit import camera, depth, normals, project, sm, tri, unit  # noqa: E402
from PIL import Image  # noqa: E402

W, IN, OUT, CAM, VJ = sys.argv[1:6]; P = {"band": 7.0, "wide": 0.25, "slope": 1.0, "ear_wide": 0.7, "ear_slope": 1.0, "bend": 0.6, "ear_bend": 1.1, "hold": 0.02, "max_mm": 2.5, "ear_max": 5.0, "its": 2, "top": 0.010, "ear_dir": 5.0, "lid": [0.9, 3.0], "slit": [0.3, 1.2], "prefer": 3.0, "corner": [2.0, 6.0], "hair_lum": 90, "bg": [16, 170]}
if len(sys.argv) > 6: P.update(json.loads(sys.argv[6]) if sys.argv[6].startswith("{") else json.load(open(sys.argv[6])))
z = dict(np.load(W + "/" + IN + ".npz")); v = v0 = z["v"].astype("f8"); f = z["f"]; t = tri(f); N = len(v); L = z["lm"]; quad = f[f[:, 3] >= 0]
E = np.unique(np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], quad[:, [2, 3]], quad[:, [3, 0]]]), 1), axis=0); ne = len(E); r = np.arange(ne); D = sparse.csr_matrix((np.r_[-np.ones(ne), np.ones(ne)], (np.r_[r, r], np.r_[E[:, 0], E[:, 1]])), (ne, N)); deg = np.maximum(np.bincount(E.ravel(), minlength=N), 1); Lap = sparse.diags(1 / deg) @ (D.T @ D)
el = np.linalg.norm(v[E[:, 1]] - v[E[:, 0]], axis=1); Le = D.T @ sparse.diags(1 / np.maximum(el, 1e-5) ** 2) @ D; ms = lambda s: splu(sparse.csc_matrix(sparse.eye(N) + (s * 1e-3) ** 2 / 4 * Le), permc_spec="MMD_AT_PLUS_A", options=dict(SymmetricMode=True), diag_pivot_thresh=0.0); wide = ms(P["band"])
seg = lambda ids: np.concatenate([np.linspace(L[a], L[b], 20) for a, b in ids]); lid = np.concatenate([z[k] for k in z if k.startswith("margin") or k.startswith("upper")]); keep = sm(P["lid"][0] * 1e-3, P["lid"][1] * 1e-3, cKDTree(lid).query(v)[0]) * sm(P["slit"][0] * 1e-3, P["slit"][1] * 1e-3, cKDTree(seg([(60, 61), (61, 62), (62, 63), (63, 64), (60, 67), (67, 66), (66, 65), (65, 64)])).query(v)[0]) * (z["a_inner"] < 0.05)
ear = np.load(W + "/gnm_%s.npz" % CAM)["ear"].astype(float); ear = ear[cKDTree(v[:len(ear)]).query(v)[1]]; ear = ms(2.0).solve(ear); y, ax, d = v[:, 1], np.abs(v[:, 0]), v[:, 2]
jaw = np.concatenate([L[a] + (L[a + 1] - L[a]) * np.linspace(0, 1, 12)[:, None] for a in range(1, 15)]); under = jaw[cKDTree(jaw[:, [0, 2]]).query(np.c_[v[:, 0], d])[1], 1]
keep = keep * np.maximum(sm(P["top"] + 0.003, P["top"] - 0.003, y) * sm(0.064, 0.054, ax) * sm(-0.001, 0.007, y - under), sm(0.35, 0.8, ear))  # painted brows, stray hair and the neck are no relief
if P.get("corner"): keep = keep * sm(P["corner"][0] * 1e-3, P["corner"][1] * 1e-3, cKDTree(L[[36, 39, 42, 45]]).query(v)[0])  # deep narrow pockets at the corners of the eyes
h = np.zeros(N); V = []
for w in json.load(open(VJ)):
    a = np.asarray(Image.open(w["image"]).convert("RGB")).astype("f8"); lum = gaussian_filter(a.mean(2), 0.7); m = binary_dilation(lum < P["hair_lum"], iterations=2) | binary_dilation((a.max(2) - a.min(2) < P["bg"][0]) & (lum > P["bg"][1]), iterations=2); V.append((camera("%s/cam_%s_s_%s.json" % (W, CAM, w["name"])), np.load("%s/nr_%s.npy" % (W, w["name"])), (~m).astype(float), w["side"]))
n0 = normals(v0, t); dr = unit(n0 * (1 - ear[:, None]) + ear[:, None] * unit(ms(P["ear_dir"]).solve(n0)))
for it in range(P["its"]):
    n = normals(v, t); T = np.zeros((N, 3)); S = np.zeros(N)
    for c, nr, ok, side in V:
        uv, p = project(v, c); fac = (n * unit(-c["R"].T @ c["t"] - v)).sum(1); buf = depth(v, t, c); s = lambda a: map_coordinates(a, [uv[:, 1], uv[:, 0]], order=1, mode="nearest"); vis = p[:, 2] < 1 / np.maximum(s(buf), 1e-3) + 0.003; q = unit(np.stack([s(nr[..., k]) for k in range(3)], 1)) * [1, -1, -1] @ c["R"]; wt = vis * s(ok) * np.maximum(fac, 0) ** P["prefer"] * sm(0.15 + 0.25 * ear, 0.3 + 0.35 * ear, fac) * np.where(side == 0, 1 - ear * 0.9, 1.0); T += wt[:, None] * q; S += wt
    conf = np.minimum(S / 0.35, 1) * keep; d = np.where(S[:, None] > 1e-3, T / np.maximum(S, 1e-3)[:, None] - n0, 0); cw = np.maximum(conf, 1e-4); low = wide.solve(d * cw[:, None]) / np.maximum(wide.solve(cw), 1e-4)[:, None]; wd = P["wide"] * (1 - ear) + P["ear_wide"] * ear; sl = P["slope"] * (1 - ear) + P["ear_slope"] * ear
    tgt = unit(n0 + sl[:, None] * (d - (1 - wd)[:, None] * low)); a, b = E.T; nt = unit(tgt[a] + tgt[b]); we = np.sqrt(np.minimum(conf[a], conf[b])) / np.maximum(el, 1e-4) * 1e-3; e = v0[b] - v0[a]  # nt . (e + hb nb - ha na) = 0
    A = sparse.csr_matrix((np.r_[-(nt * dr[a]).sum(1), (nt * dr[b]).sum(1)] * np.r_[we, we], (np.r_[r, r], np.r_[a, b])), (ne, N)); rhs = -(nt * e).sum(1) * we; hold = P["hold"] + 3.0 * (1 - np.minimum(1, conf * 3)); mx = P["max_mm"] * (1 - ear) + P["ear_max"] * ear; hold = hold * (1 + (np.abs(h) * 1e3 / mx) ** 4); B = sparse.diags(P["bend"] * (1 - ear) + P["ear_bend"] * ear) @ Lap; M = A.T @ A + B.T @ B + sparse.diags(hold ** 2)
    h = splu(sparse.csc_matrix(M), permc_spec="MMD_AT_PLUS_A", options=dict(SymmetricMode=True), diag_pivot_thresh=0.0).solve(A.T @ rhs); v = v0 + dr * h[:, None]; nn = normals(v, t); ang = lambda x: np.degrees(np.arccos(np.clip((x * unit(T)).sum(1), -1, 1)))[conf > 0.5].mean(); print(it, "relief mm rms %.2f max %.2f" % (1e3 * np.sqrt((h[conf > 0.3] ** 2).mean()), 1e3 * np.abs(h).max()), "angle to maps %.1f -> %.1f" % (ang(n0), ang(nn)), flush=True)
z["v"] = v.astype("f4"); np.savez(W + "/" + OUT + ".npz", **z)
