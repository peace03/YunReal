"""Finds camera (focal length, pose) and GNM identity + expression for one picture from MediaPipe's 478 landmarks, starting from
gnm_fit_photo.py. The mean pull of the first regression is loosened; expression is solved apart, so a grimace does not end up in the face.
Everything stays on this machine and none of the output may be committed.
python -I gnm_match.py <face_source> <landmarks .npy (468+ x 2 px)> <mp_gnm.npz> <photo_fit.npz> <w> <h> <out .npz> [focal px | 0 = sweep] [target shift .npy]"""
import json, sys
import numpy as np
from scipy.spatial.transform import Rotation as Ro

SRC, LM, MAP, FIT = sys.argv[1:5]; WD, HT = int(sys.argv[5]), int(sys.argv[6]); OUT = sys.argv[7]; F0 = float(sys.argv[8]) if len(sys.argv) > 8 else 0
g = np.load(SRC + "/gnm/gnm_head.npz"); m = np.load(MAP); ids, bc, sd = m["ids"][:468], m["bc"][:468], m["sd"][:468]; L = np.load(LM)[:468, :2]
if len(sys.argv) > 9: L = L + np.load(sys.argv[9])
at = lambda a: (a[..., ids, :] * bc[:, :, None]).sum(-2)  # landmark positions of a vertex field
en = [str(n) for n in g["expression_names"]]; keep = np.array([not n.startswith("tongue") for n in en]); T0, BI, BE = at(g["template_vertex_positions"].astype("f8")), at(g["vertex_identity_basis"].astype("f8")), at(g["expression_basis"].astype("f8"))[keep]
f0 = np.load(FIT); w0 = f0["identity"].astype("f8"); e0 = f0["expression"].astype("f8")[keep]
OVAL = [10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149, 150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109]
LIPS = [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 185, 40, 39, 37, 0, 267, 269, 270, 409, 78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 191, 80, 81, 82, 13, 312, 311, 310, 415]
px = np.ptp(L[:, 0]) / 0.145  # rough px per metre
sig = np.sqrt(1.2 ** 2 + (np.minimum(sd, 0.02) * 0.6 * px) ** 2); sig[LIPS] = np.maximum(sig[LIPS], 5.0); out = (L[:, 1] > HT - 3) | (L[:, 0] < 2); sig[out] *= 3
# along the outline a landmark may slide, across it not
N = np.tile(np.eye(2), (468, 1, 1)); o = L[OVAL]; tn = np.roll(o, -1, 0) - np.roll(o, 1, 0); tn /= np.linalg.norm(tn, axis=1)[:, None]; S2 = np.stack([sig, sig], 1)
for k, i in enumerate(OVAL): N[i] = [[tn[k, 1], -tn[k, 0]], tn[k]]; S2[i] = [max(1.8, 0), 9.0] if not out[i] else [6, 14]
FL = np.diag([1.0, -1, -1]); nw, ne = len(BI), len(BE); LE = np.where([n.startswith("lower") for n, k in zip(en, keep) if k], 0.5, 1.6)  # the open mouth of a grimace is cheap for expression, dear for identity
# one picture says little about depth: front to back the face stays near the first regression
sub = np.where(g["vertex_groups"][[str(n) for n in g["vertex_group_names"]].index("hockey_mask")] > 0.5)[0][::12]; BZ = g["vertex_identity_basis"][:, sub, 2].astype("f8").T / 0.0012 * np.sqrt(60 / len(sub)); ZZ = BZ.T @ BZ


def solve(f, lw=0.8, l0=0.15, le=None, its=30, shape=True, w=None):
    w = w0.copy() if w is None else w.copy(); e = e0.copy() if shape else np.zeros(ne); R = FL @ np.eye(3); c = np.array([WD / 2, HT / 2]); X = T0 + np.tensordot(w, BI, 1) + np.tensordot(e, BE, 1); t = np.array([0, 0, f * 0.145 / np.ptp(L[:, 0])]) - R @ X.mean(0); t[:2] += (L.mean(0) - c) * t[2] / f
    for it in range(its):
        X = T0 + np.tensordot(w, BI, 1) + np.tensordot(e, BE, 1); q = X @ R.T; p = q + t; uv = f * p[:, :2] / p[:, 2:] + c; r = uv - L
        D = np.zeros((468, 2, 3)); D[:, 0, 0] = D[:, 1, 1] = f / p[:, 2]; D[:, :, 2] = -f * p[:, :2] / p[:, 2:] ** 2; D = N @ D / S2[:, :, None]; rr = (N @ r[:, :, None])[:, :, 0] / S2
        rob = 1 / np.sqrt(1 + (np.linalg.norm(rr, axis=1) / 3) ** 2); D, rr = D * rob[:, None, None], rr * rob[:, None]
        sk = np.zeros((468, 3, 3)); sk[:, 0, 1], sk[:, 0, 2], sk[:, 1, 0], sk[:, 1, 2], sk[:, 2, 0], sk[:, 2, 1] = q[:, 2], -q[:, 1], -q[:, 2], q[:, 0], q[:, 1], -q[:, 0]
        J = [D @ sk, D]
        if shape and it > 5: J += [np.einsum("nij,jk,mnk->nim", D, R, BI), np.einsum("nij,jk,mnk->nim", D, R, BE)]
        J = np.concatenate(J, 2).reshape(936, -1); A = J.T @ J; b = J.T @ rr.ravel()
        if J.shape[1] > 6: d = np.r_[np.zeros(6), np.full(nw, lw + l0), LE]; A[np.diag_indices(len(A))] += d; A[6:6 + nw, 6:6 + nw] += ZZ; b += np.r_[np.zeros(6), lw * (w - w0) + l0 * w + ZZ @ (w - w0), LE * e]
        s = -np.linalg.solve(A + 1e-9 * np.eye(len(A)), b); R = Ro.from_rotvec(s[:3]).as_matrix() @ R; t = t + s[3:6]
        if len(s) > 6: w += s[6:6 + nw]; e += s[6 + nw:]
    cost = (rr ** 2).sum() + (lw * ((w - w0) ** 2).sum() + l0 * (w ** 2).sum() + (LE * e ** 2).sum() + (w - w0) @ ZZ @ (w - w0) if shape else 0); return dict(f=f, R=R, t=t, w=w, e=e, r=np.linalg.norm(r, axis=1), cost=cost, uv=uv)


if __name__ == "__main__":
    best = None
    for f in ([F0] if F0 else [WD * mm / 36 for mm in (18, 21, 24, 26, 28, 31, 35, 42, 50, 70)]):
        s = solve(f); a = solve(f, shape=False); ok = ~out; print("focal %2.0f mm eq: cost %.0f, landmark error px median %.2f mean %.2f; first regression, pose only: median %.2f mean %.2f; distance %.0f mm; id rms %.2f expr rms %.2f" % (f / WD * 36, s["cost"], np.median(s["r"][ok]), s["r"][ok].mean(), np.median(a["r"][ok]), a["r"][ok].mean(), 1000 * s["t"][2], np.sqrt((s["w"] ** 2).mean()), np.sqrt((s["e"] ** 2).mean())))
        if best is None or s["cost"] < best["cost"]: best = s
    e = np.zeros(383); e[keep] = best["e"]; eul = Ro.from_matrix(FL @ best["R"]).as_euler("yxz", degrees=True); print("best %.0f mm eq, yaw pitch roll" % (best["f"] / WD * 36), eul.round(1))
    np.savez(OUT, identity=best["w"].astype("f4"), expression=e.astype("f4"), R=best["R"], t=best["t"], f=best["f"], r=best["r"])
