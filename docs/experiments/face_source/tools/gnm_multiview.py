"""One GNM head for several pictures of the same invented face at once (front and both sides): a camera per picture, the 253 identity
numbers, a little expression and a smooth field of local displacements are solved together from MediaPipe landmarks, the outline of the
profile against a plain backdrop and hand marked ear points. Everything stays local, no output may be committed.
python -I gnm_multiview.py <face_source> <work> <views json> <mp_gnm.npz> <out .npz> [params json]
views json: [{"name", "image", "landmarks" (.npy, px), "side": 0 front | 1 its +x side is seen | -1, "rows": [y0, y1] of the outline, "ear": {"top": [x, y], "low": .., "back": ..}, "bias": .npy or null}]
"use" in params limits the fit to some views; the others only get their pose. Prints errors per view."""
import json, sys
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter1d
from scipy.spatial import cKDTree
from scipy.spatial.distance import cdist
from scipy.spatial.transform import Rotation as Ro

SRC, W, VJ, MAP, OUT = sys.argv[1:6]; P = {"f": 2650, "its": 26, "prior": 0.6, "expr": 2.5, "ctrl": 240, "ctrl_sigma_mm": 10.0, "ctrl_mm": 0.8, "ctrl_smooth": 5.0, "local": 1, "bias_gain": 0.8, "use": None, "sym": 0.5, "lm_px": 1.0, "lm_side_px": 2.5, "contour_px": 0.7, "ear_px": 0.5, "ear_move_mm": 8.0, "ear_turn_deg": -10, "ear_rigid": 1.0, "sock_in": 0.72, "eye_open": 1.0}
if len(sys.argv) > 6: P.update(json.loads(sys.argv[6]))
g = np.load(SRC + "/gnm/gnm_head.npz"); m = np.load(MAP); ids, bc, sd = m["ids"][:468], m["bc"][:468], np.minimum(m["sd"][:468], 0.02); V0 = g["template_vertex_positions"].astype("f8"); BI = g["vertex_identity_basis"].astype("f8"); mir = g["mirror_indices"]; fl = np.array([-1.0, 1, 1])
en = [str(n) for n in g["expression_names"]]; ke = np.array([not n.startswith("tongue") for n in en]); BE = g["expression_basis"].astype("f8")[ke]; grp = {str(n): g["vertex_groups"][i] > 0.5 for i, n in enumerate(g["vertex_group_names"])}
q = g["quads"]; tri = np.concatenate([q[:, :3], q[:, [0, 2, 3]]]); skin = grp["skin_exterior"]; tri = tri[skin[tri].all(1)]; NV = len(V0)
OVAL = [10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149, 150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109]; LIPS = [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 185, 40, 39, 37, 0, 267, 269, 270, 409, 78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 191, 80, 81, 82, 13, 312, 311, 310, 415]; BROW = [70, 63, 105, 66, 107, 46, 53, 52, 65, 55, 300, 293, 334, 296, 336, 276, 283, 282, 295, 285]; views = json.load(open(VJ)); FL = np.diag([1.0, -1, -1])


def outline(v):
    """Edge of the face against the plain backdrop, one x per row (px), from the free side."""
    a = np.asarray(Image.open(v["image"]).convert("RGB")).astype("f8"); y0, y1 = v["rows"]; s = v["side"]; bg = np.median(a[y0:y1, :12] if s > 0 else a[y0:y1, -12:], axis=(0, 1)); d = np.linalg.norm(a - bg, axis=2); x = []
    for y in range(y0, y1):
        r = d[y] if s > 0 else d[y, ::-1]; h = 0.5 * np.median(r[(i := int(np.argmax(r > 45))):i + 12]); j = np.argmax(r > h); x.append(j - (r[j] - h) / max(r[j] - r[j - 1], 1e-6) if j else np.nan)
    x = np.array(x); x = x if s > 0 else a.shape[1] - 1 - x; return np.stack([x, np.arange(y0, y1)], 1)


for v in views:
    v["L"] = np.load(v["landmarks"])[:468, :2]; bi = np.load(v["bias"])[:468] * P["bias_gain"] if v.get("bias") else np.zeros((468, 2))
    # what the detector adds on a render of the head itself
    lim = np.full(468, 6.0 if v["side"] else 3.5); lim[LIPS] = 2.0; lim[BROW + OVAL] = 0; bi *= np.minimum(1, lim / np.maximum(np.linalg.norm(bi, axis=1), 1e-6))[:, None]; v["T"] = v["L"] + bi; v["wh"] = Image.open(v["image"]).size; v["c"] = np.array(v["wh"]) / 2
    if v["side"]: v["C"] = outline(v); t = np.gradient(gaussian_filter1d(v["C"], 1.5, axis=0), axis=0); v["CN"] = np.stack([t[:, 1], -t[:, 0]], 1) / np.linalg.norm(t, axis=1)[:, None]

face = np.where(grp["hockey_mask"] | grp.get("ears", np.zeros(NV, bool)))[0]; cand = np.where(skin & (V0[:, 2] > V0[skin, 2].min() + 0.02))[0]; eyev = V0[ids].mean((0, 1)); cand = cand[(np.linalg.norm(V0[cand] - eyev, axis=1) < 0.125)]
pick = [int(np.argmin(np.linalg.norm(V0[cand] - eyev, axis=1)))]; d = np.full(len(cand), 9.0)
for _ in range(P["ctrl"] - 1): d = np.minimum(d, np.linalg.norm(V0[cand] - V0[cand[pick[-1]]], axis=1)); pick.append(int(d.argmax()))
c0 = V0[cand[pick]]; S = P["ctrl_sigma_mm"] * 1e-3; PH = np.exp(-0.5 * cdist(V0, c0) ** 2 / S ** 2); PH /= PH.sum(1, keepdims=True) + 0.15; NC = len(c0) if P["local"] else 0
kn = cKDTree(c0).query(c0, k=6)[1][:, 1:]; LAP = np.eye(len(c0)); LAP[np.repeat(np.arange(len(c0)), 5), kn.ravel()] -= 0.2; REG = (np.eye(len(c0)) + P["ctrl_smooth"] * LAP.T @ LAP) / (P["ctrl_mm"] * 1e-3) ** 2
# each ear may also move as a whole, the skin around it follows
for sg in (1, -1): er = cKDTree(V0[grp["ears"] & skin & (V0[:, 0] * sg > 0)]); PH = np.c_[PH, np.exp(-0.5 * (er.query(V0)[0] / 0.008) ** 2) * (V0[:, 0] * sg > 0.03)]
PH[:, :-2] *= 1 - P["ear_rigid"] * PH[:, -2:].max(1, keepdims=True)  # rigid: the small shifts would squash it
REG = np.block([[REG, np.zeros((len(REG), 2))], [np.zeros((2, len(REG))), np.eye(2) / (P["ear_move_mm"] * 1e-3) ** 2]]); NC = PH.shape[1] if P["local"] else 0
for k, sg in ((-2, 1), (-1, -1)):  # the mean ear stands off the head more than most: lay it back before anything is fitted
    er = V0[grp["ears"] & skin & (V0[:, 0] * sg > 0)]; c1 = er[er[:, 2] > np.quantile(er[:, 2], 0.9)].mean(0); th = np.radians(P["ear_turn_deg"]) * PH[:, k]; dx, dz = (V0[:, 0] - c1[0]) * sg, V0[:, 2] - c1[2]; V0[:, 0] = c1[0] + sg * (np.cos(th) * dx + np.sin(th) * dz); V0[:, 2] = c1[2] - np.sin(th) * dx + np.cos(th) * dz
for k, sg in ((-2, 1), (-1, -1)):  # an ear keeps its mean form; identity and expression only carry it along
    er = grp["ears"] & skin & (V0[:, 0] * sg > 0); wk = PH[:, k][None, :, None]
    for B in (BI, BE): B += wk * (B[:, er].mean(1, keepdims=True) - B)
nw, ne = len(BI), len(BE)
LX = np.array([P["expr"] * (1 if "eye" in n else 6) for n, k in zip(en, ke) if k])  # the mouth is closed and at rest


def shape(w, e, d): return V0 + np.tensordot(w, BI, 1) + np.tensordot(e, BE, 1) + (PH @ d if NC else 0)


def project(v, X): p = X @ v["R"].T + v["t"]; return P["f"] * p[:, :2] / p[:, 2:] + v["c"], p


def normals(X):
    fn = np.cross(X[tri[:, 1]] - X[tri[:, 0]], X[tri[:, 2]] - X[tri[:, 0]]); n = np.zeros_like(X)
    for k in range(3): np.add.at(n, tri[:, k], fn)
    return n / np.maximum(np.linalg.norm(n, axis=1), 1e-12)[:, None]


def rows_of(v, X, n, final=False):
    """Residuals of one view: list of (vertex ids, weights, 2x2 or 1x2 projection of the image error, error, sigma)."""
    uv, p = project(v, X); out = []; L = v["L" if final else "T"]; P3 = (uv[ids] * bc[:, :, None]).sum(1); eye = -v["R"].T @ v["t"]; vd = eye - X; vd /= np.linalg.norm(vd, axis=1)[:, None]; fac = (n * vd).sum(1)[ids].mean(1); use = np.ones(468, bool)
    pxmm = P["f"] / v["t"][2] / 1e3; base = P["lm_side_px"] if v["side"] else P["lm_px"]; sig = np.sqrt(base ** 2 + (0.6 * sd * 1e3 * pxmm) ** 2)
    if v["side"]: use = fac > 0.12
    A = np.tile(np.eye(2), (468, 1, 1)); s2 = np.stack([sig, sig], 1); o = L[OVAL]; tn = np.roll(o, -1, 0) - np.roll(o, 1, 0); tn /= np.linalg.norm(tn, axis=1)[:, None]
    for k, i in enumerate(OVAL): A[i] = [[tn[k, 1], -tn[k, 0]], tn[k]]; s2[i] = [1.5 * sig[i], 12.0] if not v["side"] else [6.0, 12.0]
    if not v["side"]: s2[np.array([10, 338, 297, 332, 284, 251, 21, 54, 103, 67, 109, 162]), 0] = 7.0  # the hair decides where the forehead ends
    for i in np.where(use)[0]:
        for k in (0, 1): out.append((ids[i], bc[i], A[i, k], A[i, k] @ (P3[i] - L[i]), s2[i, k]))
    if v["side"]:
        s = v["side"]; C, CN = v["C"], v["CN"]; ok = np.where(skin & grp["skin_exterior"] & (p[:, 2] < np.median(p[skin, 2])))[0]; y = uv[ok, 1]
        for y0 in np.arange(C[0, 1], C[-1, 1], 2.0):  # the foremost vertex of every row
            b = ok[np.abs(y - y0) < 1.6]
            if not len(b): continue
            i = b[np.argmin(s * uv[b, 0])]; j = np.argmin(np.linalg.norm(C - uv[i], axis=1))
            if np.linalg.norm(C[j] - uv[i]) < 25: out.append((np.array([i] * 3), np.array([1.0, 0, 0]), CN[j], CN[j] @ (uv[i] - C[j]), P["contour_px"]))
    ear = np.where(grp["ears"] & skin & (V0[:, 0] * v["ear_side"] > 0))[0] if v.get("ear") else []
    for k, a in (v.get("ear") or {}).items():
        ax, sg = {"top": (1, 1), "low": (1, -1), "back": (0, -v["side"] or -v["ear_side"])}[k]; i = ear[np.argmin(sg * uv[ear, ax])]; out.append((np.array([i] * 3), np.array([1.0, 0, 0]), np.eye(2)[ax], uv[i, ax] - a[ax], P["ear_px"]))
    return out, dict(lm=np.linalg.norm(P3 - L, axis=1), use=use)


def fit(use, shapefree=True, w=None, e=None, d=None, its=None):
    w = np.zeros(nw) if w is None else w.copy(); e = np.zeros(ne) if e is None else e.copy(); d = np.zeros((PH.shape[1], 3)) if d is None else d.copy()
    for v in views:
        X = shape(w, e, d); yaw = np.radians({0: 0, 1: -74, -1: 74}[v["side"]]); v["R"] = FL @ Ro.from_rotvec([0, yaw, 0]).as_matrix(); L = v["T"]; v["t"] = np.array([0, 0, P["f"] / 2.2 / 1e3]); l3 = (X[ids] * bc[:, :, None]).sum(1) @ v["R"].T; v["t"][:2] = (L.mean(0) - v["c"]) * v["t"][2] / P["f"] - l3.mean(0)[:2]; v["t"][2] -= l3.mean(0)[2]
    for it in range(its or P["its"]):
        X = shape(w, e, d); n = normals(X); on = shapefree and it > 5; ns = (nw + ne + 3 * NC) if on else 0; N = 6 * len(views) + ns; A = np.zeros((N, N)); b = np.zeros(N)
        for vi, v in enumerate(views):
            out, _ = rows_of(v, X, n); I = np.array([o[0] for o in out]); B = np.array([o[1] for o in out]); D = np.array([o[2] for o in out]); r = np.array([o[3] for o in out]); s = np.array([o[4] for o in out]); x = (X[I] * B[:, :, None]).sum(1); qv = x @ v["R"].T; p = qv + v["t"]
            r = r / s; rob = 1 / np.sqrt(1 + (r / 3) ** 2); G = np.zeros((len(r), 3)); G[:, 0] = D[:, 0] * P["f"] / p[:, 2]; G[:, 1] = D[:, 1] * P["f"] / p[:, 2]; G[:, 2] = -(D * p[:, :2]).sum(1) * P["f"] / p[:, 2] ** 2; G *= (rob / s)[:, None]; r = r * rob
            Jp = np.concatenate([np.cross(qv, G), G], 1); J = np.zeros((len(r), N)); J[:, 6 * vi:6 * vi + 6] = Jp
            if on and v["name"] in use:
                H = G @ v["R"]; k = 6 * len(views)
                xi = np.einsum("mnkj,nk->mnj", BI[:, I], B); J[:, k:k + nw] = np.einsum("mnj,nj->nm", xi, H); xe = np.einsum("mnkj,nk->mnj", BE[:, I], B); J[:, k + nw:k + nw + ne] = np.einsum("mnj,nj->nm", xe, H)
                if NC: ph = np.einsum("nkc,nk->nc", PH[I], B); J[:, k + nw + ne:] = (ph[:, :, None] * H[:, None, :]).reshape(len(r), -1)
            A += J.T @ J; b += J.T @ r
        if on:
            k = 6 * len(views); A[np.arange(k, k + nw), np.arange(k, k + nw)] += P["prior"]; b[k:k + nw] += P["prior"] * w; k += nw; A[np.arange(k, k + ne), np.arange(k, k + ne)] += LX; b[k:k + ne] += LX * e; k += ne
            if NC: A[k:, k:] += np.kron(REG, np.eye(3)); b[k:] += (REG @ d).ravel()
        st = -np.linalg.solve(A + 1e-9 * np.eye(N) * max(1, A.max() * 1e-6), b)
        for vi, v in enumerate(views): a = st[6 * vi:6 * vi + 6]; v["R"] = Ro.from_rotvec(a[:3]).as_matrix() @ v["R"]; v["t"] = v["t"] + a[3:]
        if on: k = 6 * len(views); w += st[k:k + nw]; e += st[k + nw:k + nw + ne]; k += nw + ne; d = d + st[k:].reshape(-1, 3) if NC else d
    return w, e, d


def report(w, e, d, tag):
    X = shape(w, e, d); n = normals(X); rep = {}
    for v in views:
        out, s = rows_of(v, X, n, True); c = [abs(o[3]) for o in out if o[4] == P["contour_px"]]; pm = P["f"] / v["t"][2] / 1e3
        rep[v["name"]] = dict(landmark_mm=round(float(s["lm"][s["use"]].mean() / pm), 2), outline_mm=round(float(np.mean(c) / pm), 2) if c else None, yaw_pitch_roll=Ro.from_matrix(FL @ v["R"]).as_euler("yxz", degrees=True).round(1).tolist(), px_per_mm=round(float(pm), 3))
    print(tag, json.dumps(rep)); return rep


if __name__ == "__main__":
    names = [v["name"] for v in views]; use = P["use"] or names; w, e, d = fit(use); rep = report(w, e, d, "+".join(use)); print("identity rms %.2f, expression rms %.3f, local shift mm: mean %.2f max %.2f" % (np.sqrt((w ** 2).mean()), np.sqrt((e ** 2).mean()), 1e3 * np.linalg.norm(PH @ d, axis=1)[face].mean(), 1e3 * np.linalg.norm(PH @ d, axis=1).max()))
    eye = np.array(["eye" in n for n, k in zip(en, ke) if k]); X = shape(w, e * np.where(eye, P["eye_open"], 1.0), d); X = X + P["sym"] * 0.5 * (X[mir] * fl - X)  # P["sym"] 1 = both halves the same
    # the lining of the mouth stays clear of the cheeks
    sk = grp["mouth_sock"] & ~skin; dl = cKDTree(X[grp["upper_lip"] | grp["lower_lip"]]).query(X)[0]; fa = np.clip((dl - 0.0015) / 0.006, 0, 1) * sk; fa[grp["teeth"] | grp["gums"] | grp["tongue"]] = 0.75; ly = X[grp["upper_lip"] | grp["lower_lip"], 1].mean(); X[:, 0] *= 1 - (1 - P["sock_in"]) * fa; X[:, 1] += (1 - P["sock_in"]) * fa * (ly - X[:, 1]); X[:, 2] -= 0.006 * fa
    cams = {v["name"]: dict(R=v["R"].tolist(), t=v["t"].tolist(), f=P["f"], cx=v["c"][0], cy=v["c"][1], w=v["wh"][0], h=v["wh"][1]) for v in views}; np.savez(OUT, vertices=X.astype("f4"), identity=w.astype("f4"), expression=e.astype("f4"), cams=json.dumps(cams), report=json.dumps(rep))
