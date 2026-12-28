"""Runs AnyHair (Apache-2.0, native library built from its source) on a hair volume and stores the strands for the renders.
python -I hair_grow.py <anyhair source> <any_hair_core.dll> <work> <head> <volume> <out> [params json]"""
import json, os, sys, time
import numpy as np
from scipy.sparse import coo_matrix
from scipy.spatial import cKDTree
from scipy.sparse.csgraph import connected_components

SRC, DLL, WORK, HEAD, VOL, OUT = sys.argv[1:7]; sys.path.insert(0, SRC); sys.dont_write_bytecode = True
from anyhair import model  # noqa: E402

P = {"solve": {"front_axis": "NEG_Y", "strand_count": 90000, "points_per_strand": 40, "flow_precision": "ULTRA_FINE", "root_radius_mm": 0.04, "tip_radius_mm": 0.012}, "points": 40, "baby": 1400, "fly": 0.05, "seed": 4}
if len(sys.argv) > 7: q = json.loads(sys.argv[7]); P["solve"].update(q.pop("solve", {})); P.update(q)
rng = np.random.default_rng(P["seed"]); up = lambda a: np.c_[a[:, 0], -a[:, 2], a[:, 1]]; back = lambda a: np.c_[a[:, 0], a[:, 2], -a[:, 1]]
z = dict(np.load(WORK + "/" + HEAD + ".npz")); s = np.load(WORK + "/" + VOL + ".npz"); v, f = z["v"].astype("f8"), z["f"]
F = s["f"][:, :3]; _, lab = connected_components(coo_matrix((np.ones(len(F) * 2), (F[:, [0, 1]].ravel(), F[:, [1, 2]].ravel())), (len(s["v"]), len(s["v"]))), False)
F = F[lab[F[:, 0]] == np.bincount(lab[F[:, 0]]).argmax()] if P.get("one", 1) else F  # crumbs of the fused shell go
t = time.time(); r = model.solve_groom_mesh(model.MeshData(up(s["v"][np.unique(F)]), np.unique(F, return_inverse=True)[1].reshape(-1, 3)), P["solve"], native_lib=DLL)  # with the bust passed as head= the solver rejects most roots, so skin contact is solved below
print("solve %.1f s," % (time.time() - t), r.curve_count, "curves", {k: r.stats[k] for k in ("guide_curve_count", "macro_lock_count", "active_triangle_count", "crown_bridge_curve_count")})
o = r.curves["offsets"]; p = back(r.points["positions_xyz"]); rad = r.points["radius"]; n = np.diff(o); use = np.where((r.curves["groom_guide"] == 0) & (n > 3))[0]; M = P["points"]
cut = np.clip(rng.exponential(0.055, len(n)), 0, 0.30); own = np.repeat(np.arange(len(n)), n); step = np.r_[0, np.linalg.norm(np.diff(p, axis=0), axis=1)]; step[o[:-1]] = 0; arc = np.cumsum(step); arc -= np.repeat(arc[o[:-1]], n); L = np.zeros(len(n)); np.maximum.at(L, own, arc)
use = use[L[use] > 0.012]; key = own * 2.0 + arc / np.maximum(L[own], 1e-9); u = np.linspace(0, 1, M); tip = p[o[1:] - 1]; face = (tip[:, 2] > -0.045) & (tip[:, 1] > P.get("fringe_y", -0.075)) & (np.abs(tip[:, 0]) < P.get("fringe_x", 1.0)); cut = np.where(face, cut + rng.uniform(0, 0.30, len(n)), cut); at = (use[:, None] * 2.0 + u * (1 - cut[use])[:, None]).ravel()  # uneven ends: the volume ends blunt
g = np.stack([np.interp(at, key, p[:, k]) for k in range(3)], 1).reshape(-1, M, 3); gr = np.interp(at, key, rad).reshape(-1, M)
print("length mm", np.round(np.percentile(L[use], [5, 50, 95]) * 1000), "radius um", np.round(np.percentile(gr[:, 0], [5, 50, 95]) * 1e6))
if "part_x" in P:  # hairs that run along the parting instead of leaving it lie on top there and mirror the light behind as a grey patch
    on = (np.abs(g[:, :, 0] - P["part_x"]) < 0.014) & (g[:, :, 1] > 0.075); stay = on[:, int(M * 0.35):].any(1) | (g[:, -1, 1] > 0.055); stay &= rng.uniform(size=len(g)) > P.get("part_keep", 0.4); print("dropped along the parting", int(stay.sum())); g, gr, use = g[~stay], gr[~stay], use[~stay]
# finish: a share of loose hairs, nothing inside the skin, and the short hairs of the hairline (own, AnyHair has none)
sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1)); unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-9)
fly = r.curves["flyaway_key"][use] < P["fly"]; spread = rng.normal(0, 1, (len(g), 1, 3)) * P.get("spread_mm", 0) * 1e-3 * [1, 0.35, 1]; g += spread * sm(0.45, 1.0, u)[None, :, None] ** 1.5  # breaks the pointed ends of the locks
nz = np.cumsum(rng.normal(0, 1, (len(g), M, 3)), 1) / np.sqrt(M); g += nz * u[None, :, None] * np.where(fly, 0.0065, 0.0009)[:, None, None]
t3 = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); fn = np.cross(v[t3[:, 1]] - v[t3[:, 0]], v[t3[:, 2]] - v[t3[:, 0]]); vn = np.zeros_like(v)
for k in range(3): np.add.at(vn, t3[:, k], fn)
vn = unit(vn); tree = cKDTree(v)
for _ in range(2): d, i = tree.query(g[:, 1:].reshape(-1, 3), workers=4); h = ((g[:, 1:].reshape(-1, 3) - v[i]) * vn[i]).sum(1); push = np.clip(0.0008 - h, 0, 0.03) * (d < 0.035); g[:, 1:] += (vn[i] * push[:, None]).reshape(-1, M - 1, 3)
# one even canopy over the crown: the separate locks of the volume stand up as tufts
C = np.array([0, 0.015, -0.075]); top = v[(v[:, 1] > 0) & (z["a_inner"] < 0.1) & (np.abs(v[:, 0]) < 0.0715)] - C; kd = cKDTree(unit(top)); tr = np.linalg.norm(top, axis=1)
i = np.arange(4000) + 0.5; ph = np.arccos(1 - 2 * i / 4000); th = np.pi * (1 + 5 ** 0.5) * i; S = np.stack([np.cos(th) * np.sin(ph), np.cos(ph), np.sin(th) * np.sin(ph)], 1); S = S[S[:, 1] > -0.1]
q = (g - C).reshape(-1, 3); qr = np.linalg.norm(q, axis=1); qd = q / qr[:, None]; near = qd[:, 1] > -0.05; dd, i = kd.query(qd[near], k=6, workers=4); h = qr[near] - (tr[i] / (dd + 0.01)).sum(1) / (1 / (dd + 0.01)).sum(1)
pickd = rng.choice(near.sum(), 400000); hk = cKDTree(qd[near][pickd]); E = np.quantile(h[pickd][hk.query(S, k=160, workers=4)[1]], 0.85, axis=1); dd = np.arccos(np.clip(S @ S.T, -1, 1)); kn = np.exp(-(dd / 0.17) ** 2); E = kn @ E / kn.sum(1)
dd, i = cKDTree(S).query(qd[near], k=8, workers=4); wt = np.exp(-(dd / 0.05) ** 2) + 1e-9; e = 0.8 * (E[i] * wt).sum(1) / wt.sum(1); cutd = np.maximum(h - e, 0) * 0.78 * sm(0.0, 0.35, qd[near][:, 1]) * ~np.repeat(fly, M)[near]; q[near] -= qd[near] * cutd[:, None]; g = (q + C).reshape(-1, M, 3)
d, i = tree.query(g[:, 0]); g[:, 0] = np.where((d < 0.012)[:, None], v[i] - vn[i] * 0.0006, g[:, 0])
for _ in range(3): g[:, 1:-1] = 0.25 * g[:, :-2] + 0.5 * g[:, 1:-1] + 0.25 * g[:, 2:]
line = lambda p: np.interp(np.degrees(np.arctan2(np.abs(p[:, 0]), p[:, 2] + 0.07)), [0, 18, 32, 44, 54, 62, 70, 80, 105, 118, 135, 180], [0.066, 0.065, 0.059, 0.046, 0.028, 0.006, 0.010, 0.027, 0.022, -0.03, -0.062, -0.0635]); hv = line(v)
cand = np.where((v[:, 1] - hv > -0.0035) & (v[:, 1] - hv < 0.007) & (v[:, 2] > -0.085) & (np.abs(v[:, 0]) < 0.0705) & (z["a_inner"] < 0.1))[0]; m = P["baby"]; i = rng.choice(cand, m); q = vn[i]; ax = np.abs(v[i, 0])
flow = unit(np.stack([np.sign(v[i, 0] - 0.01) * 0.8, 0.40 - 1.2 * sm(0.03, 0.055, ax), np.full(m, -0.45)], 1) + rng.normal(0, 0.30, (m, 3))); flow = unit(flow - q * (flow * q).sum(1)[:, None]); ln = rng.uniform(0.006, 0.022, m)[:, None, None]; w = u[None, :, None]
b = v[i][:, None] + rng.normal(0, 0.001, (m, 1, 3)) + (flow[:, None] * w + q[:, None] * (0.38 * w - 0.30 * w * w) + np.array([0, -0.30, 0]) * w * w) * ln
gr = P.get("radius_um", 36) * 1e-6 * rng.uniform(0.75, 1.15, (len(g), 1)) * (1 - 0.7 * sm(0.65, 1.0, u))[None]; br = np.full((m, 1), 1.9e-5) * (1 - 0.8 * u)[None]
g = np.concatenate([g, b]); gr = np.concatenate([gr, br]); z["a_scalp"] = (sm(-0.001, 0.010, v[:, 1] - hv) * ~((np.abs(v[:, 0]) > 0.071) & (v[:, 1] < 0.03) & (v[:, 2] > -0.085)) * (v[:, 1] > -0.08)).astype("f4")
z["groom"], z["groom_r"] = g.astype("f4"), gr.astype("f4"); z["groom_dull"] = (np.exp(-(np.abs(g[..., 0] - P.get("part_x", 0)) / 0.036) ** 2) * sm(0.050, 0.080, g[..., 1])).astype("f4"); z["volume_v"], z["volume_f"] = s["v"], s["f"]
np.savez(WORK + "/" + OUT + ".npz", **z); print(OUT, len(g), "strands")
