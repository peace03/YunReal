"""Do the model's own expression blend shapes still work on a freely moved head? Aims a few poses with least effort in the expression basis, adds the subdivided offsets to the finished head and its teeth, gums and tongue.
python -I expr_test.py <face_source> <work> <head> <gnm npz> <out prefix>   -> <work>/<prefix>_<pose>.npz"""
import os, sys
import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gnm_vertex_fit as K  # noqa: E402

SRC, W, HEAD, GNM, OUT = sys.argv[1:6]; gn = np.load(SRC + "/gnm/gnm_head.npz", allow_pickle=True); g = np.load(W + "/" + GNM); z = dict(np.load("%s/%s.npz" % (W, HEAD))); B = gn["expression_basis"].astype("f8"); G = {str(n): gn["vertex_groups"][i] > 0.5 for i, n in enumerate(gn["vertex_group_names"])}; T = gn["template_vertex_positions"].astype("f8"); used = g["used"]; v = g["v"].astype("f8")
a, b = T[used] - T[used].mean(0), v - v.mean(0); U, S, Vt = np.linalg.svd(a.T @ b); R = (U @ Vt).T; k = S.sum() / (a ** 2).sum(); print("scale of the model on this head %.4f" % k)
full = np.zeros_like(T); full[used] = v; L = z["lm"]; sk = np.where(G["skin_exterior"][used])[0]; at = lambda p, r, sel=None: (lambda i: i[np.linalg.norm(v[i] - p, axis=1) < r])(sk if sel is None else sel)
up = np.where(G["upper_lip"][used])[0]; lo = np.where(G["lower_lip"][used])[0]; rest = at(np.array([0, 0.06, 0.0]), 0.05); chin = at(L[8], 0.012); W0 = 1e-3


def solve(goals, lam):
    """goals: [(skin vertices, wanted offset in mm)]; least coefficients that reach them on average."""
    A, r = [], []
    for ids, d in goals:
        m = (B[:, used[ids]] * k) @ R.T; A.append(m.mean(1).T * 1e3); r.append(np.array(d, float))
    A, r = np.concatenate(A), np.concatenate(r); c = A.T @ np.linalg.solve(A @ A.T + lam * np.eye(len(r)), r); print("   reached mm", np.round(A @ c, 1).tolist()); return c


eyes = z["eye"][:, :3]; lid = lambda e, s: np.array([i for i in at(e + [0, 0, 0.014], 0.016) if (v[i, 1] - e[1]) * s > 0.002 and (v[i, 1] - e[1]) * s < 0.0065 and abs(v[i, 0] - e[0]) < 0.006]); corner = lambda j: at(L[j], 0.005); still = [(rest, [0, 0, 0])]
poses = {"open": [(lo, [0, -15, -4]), (chin, [0, -15, -5]), (up, [0, 0.5, 0])] + still, "smile": [(corner(48), [-6, 5, -3]), (corner(54), [6, 5, -3]), (chin, [0, 0, 0])] + still, "blink": [(lid(e, 1), [0, -8, 1]) for e in eyes] + [(lid(e, -1), [0, 1, 0]) for e in eyes] + still, "pucker": [(corner(48), [6, 0, 4]), (corner(54), [-6, 0, 4]), (up, [0, 0, 4]), (lo, [0, 0, 4])] + still}
for name, goals in poses.items():
    print(name); c = solve(goals, 0.02); d = (np.tensordot(c, B, 1) * k) @ R.T; s1, f1, _ = K.subdivide(d[used], g["f"], {}); s2, _, _ = K.subdivide(s1, f1, {}); q = dict(z); q["v"] = (z["v"] + s2).astype("f4")
    near = np.where(z["v"][:, 2] > -0.03)[0]; tr = cKDTree(z["v"][near]); fol = lambda x: (lambda dd, ii: (s2[near][ii] * (1 / np.maximum(dd, 1e-5) ** 2)[..., None]).sum(-2) / (1 / np.maximum(dd, 1e-5) ** 2).sum(-1)[..., None])(*tr.query(x, k=4))  # lines, lashes and brows follow the skin next to them, the sheet in the inner corner is rebuilt from these lines
    for key in ("lm", "upper0", "upper1", "margin0", "margin1", "mk_wing0", "mk_wing1"):
        if key in z: q[key] = (z[key] + fol(z[key].astype("f8"))).astype(z[key].dtype)
    for key in ("hair", "mk_lash", "fuzz"):
        if key in z: q[key] = (z[key] + fol(z[key][:, 0].astype("f8"))[:, None]).astype("f4")
    gap = lambda d, i: (lambda u, w: float(np.mean([np.interp(x, *(lambda o: (np.abs(u[o, 0]), u[o, 1]))(np.argsort(np.abs(u[:, 0])))) - np.interp(x, *(lambda o: (np.abs(w[o, 0]), w[o, 1]))(np.argsort(np.abs(w[:, 0])))) for x in abs(z["eye"][i][0]) + np.linspace(-0.004, 0.004, 9)])))(d["upper%d" % i], (lambda m: m[m[:, 1] < (m[:, 1].max() + m[:, 1].min()) / 2] if d is z else q["margin%d" % i][z["margin%d" % i][:, 1] < (z["margin%d" % i][:, 1].max() + z["margin%d" % i][:, 1].min()) / 2])(d["margin%d" % i]))
    q["lid_open"] = np.array([np.clip(gap(q, i) / gap(z, i), 0, 1) for i in range(len(z["eye"]))]) if "upper0" in z else np.ones(2); print("   lids open", q["lid_open"].round(2).tolist())  # the model's blink leaves the inner corner ajar: the sheet closes with the middle of the lids
    for p, key in (("teeth", G["teeth"]), ("gums", G["gums"] & ~G["teeth"]), ("tongue", G["tongue"])):
        quads = gn["quads"]; f = quads[(G["teeth"][quads].all(1) if p == "teeth" else G["gums"][quads].all(1) & ~G["teeth"][quads].all(1) if p == "gums" else G["tongue"][quads].all(1))]; ids = np.unique(f[f >= 0])
        if len(ids) == len(z["p_%s_v" % p]): q["p_%s_v" % p] = (z["p_%s_v" % p] + d[ids]).astype("f4")
        else: print("   part not moved", p, len(ids), len(z["p_%s_v" % p]))
    t = K.tri(z["f"]); e0 = np.linalg.norm(z["v"][t[:, 1]] - z["v"][t[:, 0]], axis=1); e1 = np.linalg.norm(q["v"][t[:, 1]] - q["v"][t[:, 0]], axis=1); print("   edge stretch 99.9%% %.2f" % np.percentile(e1 / np.maximum(e0, 1e-7), 99.9), "largest offset mm %.1f" % (1e3 * np.linalg.norm(d[used], axis=1).max())); np.savez("%s/%s_%s.npz" % (W, OUT, name), **q)
