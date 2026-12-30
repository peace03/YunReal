"""Make-up as layers of their own: writes masks (a_mk_*) and a second set of lashes into a finished head, the head itself stays as it is.
shading_skin.py blends them with the strengths in look["makeup"]; the render option "mk" scales all of them, 0 takes the make-up off.
python -I makeup.py <work> <in> <out> [params json]"""
import json, sys
import numpy as np
from scipy.spatial import cKDTree

WORK, IN, OUT = sys.argv[1:4]
P = {"seed": 11, "liner_mm": [0.5, 1.5], "liner_in": 0, "wing_mm": 3.0, "wing_up": 0.5, "blush": [[0.036, -0.028, 0.018, 0.013, 0.30, 1.0]], "lashes": 60, "lash_mm": 8.0, "lash_um": 60, "low_lashes": 24, "low_mm": 3.5, "roll_mm": 3.0, "groove_mm": 7.0, "lip_in_mm": 7.5, "lip_edge_mm": 3.0}
if len(sys.argv) > 4: P.update(json.loads(sys.argv[4]) if sys.argv[4].startswith("{") else json.load(open(sys.argv[4])))
rng = np.random.default_rng(P["seed"]); sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1)); G = lambda x, s: np.exp(-0.5 * (x / s) ** 2); unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-9)
z = dict(np.load(WORK + "/" + IN + ".npz")); v = z["v"].astype("f8"); L = z["lm"]; N = len(v); ax = np.abs(v[:, 0]); front = v[:, 2] > -0.045
M = {k: np.zeros(N) for k in ("liner", "shadow", "under", "groove", "roll", "blush", "lip", "lipin", "lipedge", "base")}; st, sr = [], []
for i, e in enumerate(z["eye"]):
    s = np.sign(e[0]); up, lo = z["upper%d" % i], z["margin%d" % i]; up, lo = (q[np.argsort(np.abs(q[:, 0]))] for q in (up, lo)); a, b = np.abs(up[0, 0]), np.abs(up[-1, 0]); near = np.where((np.linalg.norm(v - e[:3], axis=1) < 0.040) & front & (v[:, 0] * s > 0))[0]; q = v[near]; u = (np.abs(q[:, 0]) - a) / (b - a)
    if P.get("liner_in"):  # the opening ends where the ball ends; the line runs on along the upper lid into the inner corner
        k0 = L[42 if s > 0 else 39]; t = np.linspace(0, 1, 30)[:-1]; a0 = up[:1]; px = np.c_[k0[0] + (a0[0, 0] - k0[0]) * t, k0[1] + (a0[0, 1] + P["liner_in"] * 1e-3 - k0[1]) * t ** 0.8]; sk = np.where((np.linalg.norm(v - e[:3], axis=1) < 0.030) & front)[0]; dk, ik = cKDTree(v[sk][:, :2]).query(px, k=6); inn = np.c_[px, v[sk][ik][..., 2].max(1) + 0.0002]; up = np.r_[inn, up]; a = abs(up[0, 0]); u = (np.abs(q[:, 0]) - a) / (b - a); z["upper%d" % i] = up.astype("f4")
    # the line follows the lid and runs on past the outer corner, a little upwards
    t = np.linspace(0, 1, 24)[1:, None]; d0 = unit(up[-1] - up[-30]); d1 = np.array([s, P["wing_up"], -0.55]); wing = up[-1] + (d0 * [1, 0.2, 1] * t + unit(d1) * t ** 2 * 1.2) * P["wing_mm"] * 1e-3 / 2.0; c = np.r_[up, wing]; w = np.r_[np.linspace(0, 1, len(up)) ** 1.6 * (P["liner_mm"][1] - P["liner_mm"][0]) + P["liner_mm"][0], P["liner_mm"][1] * (1 - 0.85 * t[:, 0])]
    j = near[np.linalg.norm(v[near] - e[:3], axis=1) > e[3] + 0.0002]; pw = np.r_[up[-12:-1:5], wing]; k = cKDTree(v[j][:, :2]).query(pw[:, :2], k=4)[1]; pw[3:, 2] = np.maximum(v[j][k].max(1)[3:, 2] + 0.00005, pw[3:, 2] - 0.002); z["mk_wing%d" % i] = pw.astype("f4")  # drawn on the skin as a stroke, the mesh is too coarse for a fine tip
    d, k = cKDTree(c).query(q); M["liner"][near] = np.maximum(M["liner"][near], sm(1.15, 0.45, d * 1e3 / w[k]) * (q[:, 1] > np.interp(np.abs(q[:, 0]), np.abs(lo[:, 0]), lo[:, 1]) + 0.0004))
    yu = np.interp(np.abs(q[:, 0]), np.abs(up[:, 0]), up[:, 1]); yl = np.interp(np.abs(q[:, 0]), np.abs(lo[:, 0]), lo[:, 1]); h = q[:, 1] - yu; g = yl - q[:, 1]; band = lambda a0, a1, b0, b1: sm(a0, a1, u) * sm(b1, b0, u)
    M["shadow"][near] = np.exp(-np.maximum(h, 0) / 0.0045) * sm(-0.0015, 0.0005, h) * band(-0.10, 0.45, 1.05, 1.42) * (0.55 + 0.45 * sm(0.3, 1.0, u))
    M["under"][near] = np.exp(-np.maximum(g, 0) / 0.0012) * sm(-0.001, 0.0003, g) * band(0.25, 0.80, 1.0, 1.18)
    M["groove"][near] = G(g - (P["groove_mm"] - 1.2 * np.abs(2 * u - 1) ** 2) * 1e-3, 0.0014) * band(-0.02, 0.30, 0.70, 1.05); M["roll"][near] = G(g - P["roll_mm"] * 1e-3, 0.0014) * band(0.0, 0.25, 0.75, 1.0)
    # mascara: longer, darker lashes in small pointed groups, longest above the outer third
    for cnt, cv, ln0, r0, sg in ((P["lashes"], up, P["lash_mm"], P["lash_um"], 1), (P["low_lashes"], lo, P["low_mm"], 0.6 * P["lash_um"], -1)):
        grp = np.sort(rng.uniform(0.04, 0.99, max(cnt // 4, 1)))
        for x in np.sort(rng.uniform(0.04 if sg > 0 else 0.30, 0.99, cnt)):
            gc = grp[np.argmin(np.abs(grp - x))]; p = cv[int(x * (len(cv) - 1))] + [0, sg * 0.0002, 0.0002]; fan = ((x - 0.40) * 1.45 + (gc - x) * 6 + rng.normal(0, 0.05)) * s; ln = ln0 * 1e-3 * (0.50 + 0.50 * sm(0, 0.72, x)) * rng.uniform(0.78, 1.06); t = np.linspace(0, 1, 8)[:, None]
            d0 = unit(np.array([fan * 0.60, -0.30, 1.0]) if sg > 0 else np.array([fan * 0.7, -0.55, 0.75])); be = np.array([fan * 0.40, 0.95, -0.22]) if sg > 0 else np.array([fan * 0.25, 0.05, -0.12]); st.append(p + (d0 * t + be * t * t) * ln); sr.append(r0 * 1e-6 * (1 - 0.88 * t[:, 0] ** 1.3))
for cx, cy, sx, sy, rot, amt in P["blush"]:  # edges fade over centimetres
    p, q = ax - cx, v[:, 1] - cy; p, q = p * np.cos(rot) + q * np.sin(rot), q * np.cos(rot) - p * np.sin(rot); M["blush"] = np.maximum(M["blush"], amt * np.exp(-0.5 * ((p / sx) ** 2 + (q / sy) ** 2)) * sm(-0.055, -0.02, v[:, 2]))
ld = cKDTree(np.concatenate([np.linspace(L[a], L[a + 1], 20) for a in range(60, 67)] + [np.linspace(L[67], L[60], 20)])).query(v)[0]; M["lip"] = z["a_lip"] * 1.0; o = np.concatenate([np.linspace(L[a], L[a + 1], 20) for a in range(48, 59)] + [np.linspace(L[59], L[48], 20)]); M["lipedge"] = z["a_lip"] * sm(P["lip_edge_mm"] * 1e-3, 0.0002, cKDTree(o).query(v)[0]); M["lipin"] = sm(P["lip_in_mm"] * 1e-3, 0.0008, ld)
if P.get("brow"):  # powder under the brow hairs: soft edges, open towards the nose, pointed towards the temple; lower edge firmer than the upper one
    B = P["brow"]; M["brow"] = np.zeros(N)
    for s, ids in ((1, [22, 23, 24, 25, 26]), (-1, [21, 20, 19, 18, 17])):
        c = L[ids][:, :2]; t0 = np.linspace(0, 1, 5); x = np.linspace(-0.04, 1.04, 120); pc = np.polyfit(t0, c[:, 0], 3), np.polyfit(t0, c[:, 1], 3); q = np.c_[np.polyval(pc[0], x), np.polyval(pc[1], x) - B["down_mm"] * 1e-3]; d, k = cKDTree(q).query(v[:, :2]); h = v[:, 1] - q[k, 1]; w = B["half_mm"] * 1e-3 * np.interp(x[k], [0, 0.15, 0.6, 0.85, 1.04], B.get("shape", [0.85, 1.0, 1.0, 0.72, 0.25]))
        M["brow"] = np.maximum(M["brow"], np.where(h > 0, sm(1.35, 0.30, d / w), sm(1.15, 0.55, d / w)) * np.interp(x[k], [-0.04, 0.05, 0.16, 0.38, 0.75, 1.04], [0.0, 0.08, 0.35, 0.85, 1.0, 0.75]) * (v[:, 2] > -0.03) * (v[:, 0] * s > 0))
ed = np.min([np.linalg.norm(v - e[:3], axis=1) for e in z["eye"]], 0); M["base"] = (1 - z["a_lip"]) * (1 - z["a_inner"]) * sm(0.0165, 0.021, ed)
mid = np.interp(-v[:, 1], -L[27:31, 1], L[27:31, 0]); X, Y = (v[:, 0] - mid) * 1e3, v[:, 1] * 1e3; fr = (v[:, 2] > -0.02) * 1.0; mg = lambda p, s: np.exp(-0.5 * (p / s) ** 2)
if P.get("contour"):  # shade from the inner end of the brow down both sides of the bridge: [[y, distance from the middle, width, strength], ..] from top to bottom, mm
    c = np.array(P["contour"], float)[::-1]; at = lambda j: np.interp(Y, c[:, 0], c[:, j], left=np.nan, right=np.nan); q = np.nan_to_num(at(3) * np.exp(-0.5 * ((np.abs(X) - at(1)) / at(2)) ** 2)); M["contour"] = q * fr
if P.get("ridge"):  # thin straight light on the bridge, small round one on the tip
    r = P["ridge"]; M["ridge"] = np.maximum(mg(X, r["s"]) * sm(r["to"] - 3, r["to"] + 3, Y) * sm(r["from"] + 4, r["from"] - 4, Y), r["tip"][3] * np.exp(-0.5 * (((X - r["tip"][0]) / r["tip"][2]) ** 2 + ((Y - r["tip"][1]) / r["tip"][2]) ** 2))) * fr; z["a_shine"] = np.maximum(z["a_shine"], r["shine"] * M["ridge"]).astype("f4")
if P.get("lipcorner"): r = P["lipcorner"]; M["lipcorner"] = sum(np.exp(-0.5 * (((v[:, 0] - L[j, 0] - np.sign(L[j, 0]) * r["out"] * 1e-3) / (r["s"] * 1.3e-3)) ** 2 + ((v[:, 1] - L[j, 1]) / (r["s"] * 0.7e-3)) ** 2)) for j in (48, 54)) * fr; M["lipcorner"] = np.maximum(M["lipcorner"], r["below"] * mg(v[:, 0] * 1e3, 9.0) * mg(Y - L[57, 1] * 1e3 + r["below_at"], 1.7) * fr)
if P.get("tri"):
    M["tri"] = np.zeros(N)
    for e, ids in zip(z["eye"], ([42, 43, 44, 45, 46, 47], [39, 38, 37, 36, 41, 40]) if z["eye"][0][0] > 0 else ([39, 38, 37, 36, 41, 40], [42, 43, 44, 45, 46, 47])):
        s = np.sign(e[0]); K = L[ids]; ex = np.abs(K[:, 0]); u = (v[:, 0] * s - ex[0]) / (ex[3] - ex[0]); lw = np.interp(u, [0, 0.33, 0.74, 1, 1.3], [K[0, 1], K[5, 1], K[4, 1], K[3, 1], K[3, 1] + 0.001]); g = (lw - v[:, 1]) * 1e3; w = (np.linalg.norm(v - e[:3], axis=1) < 0.036) & (v[:, 0] * s > 0) & front
        M["tri"] += w * sm(0.45, 0.92, u) * sm(1.30, 1.02, u) * np.exp(-np.maximum(g, 0) / (P["tri"] * (0.6 + 0.7 * np.clip(u, 0, 1)))) * sm(-1.6, 0.0, g)
if P.get("strokes"):  # soft dark lines and spots on both sides: {layer: [{"p": [[x, y], ..] mm, "s": width mm, "a": strength}, ..]}, e.g. crease of the nose wing, nostril
    for name, items in P["strokes"].items():
        M[name] = np.zeros(N)
        for q in items:
            c = np.array(q["p"], float); c = np.stack([np.interp(np.linspace(0, len(c) - 1, 60), np.arange(len(c)), c[:, j]) for j in (0, 1)], 1); w = np.sin(np.pi * np.linspace(0.12, 0.88, 60)) if len(q["p"]) > 2 else np.ones(60)
            for s in (1, -1): d, k = cKDTree(c).query(np.c_[X * s, Y]); M[name] = np.maximum(M[name], q["a"] * w[k] * mg(d, q["s"]) * fr)
if P.get("ring"):  # warm shade that follows the whole opening, strongest below and outside: reach below, reach above, mm
    M["ring"] = np.zeros(N)
    for i, e in enumerate(z["eye"]):
        s = np.sign(e[0]); up, lo = (q[np.argsort(np.abs(q[:, 0]))] for q in (z["upper%d" % i], z["margin%d" % i])); a, b = np.abs(up[0, 0]), np.abs(up[-1, 0]); q = np.abs(v[:, 0]); u = (q - a) / (b - a); near = (np.linalg.norm(v - e[:3], axis=1) < 0.040) & front & (v[:, 0] * s > 0); g = (np.interp(q, np.abs(lo[:, 0]), lo[:, 1]) - v[:, 1]) * 1e3; h = (v[:, 1] - np.interp(q, np.abs(up[:, 0]), up[:, 1])) * 1e3
        side_ = np.hypot(np.maximum(np.maximum(-u, u - 1), 0) * (b - a) * 1e3, 0); M["ring"] += near * np.exp(-np.hypot(side_, np.maximum(g, 0)) / P["ring"][0]) * np.exp(-np.maximum(h, 0) / P["ring"][1]) * (0.45 + 0.55 * sm(0.1, 0.9, u))
if P.get("lipup"): lm = np.concatenate([np.linspace(L[a], L[a + 1], 20) for a in range(60, 64)]); lm = lm[np.argsort(lm[:, 0])]; M["lipup"] = z["a_lip"] * sm(-0.0004, 0.0006, v[:, 1] - np.interp(v[:, 0], lm[:, 0], lm[:, 1])) * fr
for k, m in M.items(): z["a_mk_" + k] = np.clip(m, 0, 1).astype("f4")
z["mk_lash"], z["mk_lash_r"] = np.array(st, "f4"), np.array(sr, "f4"); np.savez(WORK + "/" + OUT + ".npz", **z); print(OUT, "make-up masks", {k: (round(float(m.max()), 2), int((m > 0.1).sum())) for k, m in M.items()}, "lashes", len(st))
