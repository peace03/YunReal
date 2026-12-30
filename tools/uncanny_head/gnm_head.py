"""GNM Head v4 -> <work>/gnm_<name>.npz for sculpt.py: skin quads, eyeballs, teeth, gums, tongue; metres, Y up, +Z front, middle of the eyes at the origin.
python -I gnm_head.py <face_source> <work> <name>                                       the mean head
                                                  <seed>                                a random invented head from the model's identity space
                                                  <solution .npz> [outer eye corners mm]   the head solved by gnm_multiview.py"""
import sys
import numpy as np

SRC, W, NAME, *A = sys.argv[1:]; z = np.load(SRC + "/gnm/gnm_head.npz"); v = z["template_vertex_positions"].astype("f8")
if A and A[0].isdigit(): w = np.random.default_rng(int(A[0])).normal(0, 0.7, len(z["vertex_identity_basis"])); w[170:] = 0; v = v + np.tensordot(w, z["vertex_identity_basis"], 1)  # 170 of the 253 numbers shape the head, the rest eyes and teeth
elif A: v = np.load(A[0])["vertices"].astype("f8")
if len(A) > 1:
    L = [(v[a[0::2].astype(int)] * (a[1::2] / a[1::2].sum())[:, None]).sum(0) for a in (np.array(l.split(), float) for l in open(SRC + "/gnm/head_sparse_68.txt")) if len(a) == 6]; v = v * float(A[1]) * 1e-3 / np.linalg.norm(L[45] - L[36])
g = {str(n): z["vertex_groups"][i] > 0.5 for i, n in enumerate(z["vertex_group_names"])}; q = z["quads"]; on = lambda k: g[k][q].all(1)


def compact(f): used = np.unique(f[f >= 0]); m = np.full(len(v) + 1, -1); m[used] = np.arange(len(used)); return v[used], m[f], used


def sphere(p): x = np.linalg.lstsq(np.c_[2 * p, np.ones(len(p))], (p ** 2).sum(1), rcond=None)[0]; return np.r_[x[:3], np.sqrt(x[3] + (x[:3] ** 2).sum())]


sv, sf, used = compact(q[on("skin")]); eyes = np.array(sorted((sphere(v[g[s] & g["scleras"]]) for s in ("left_eye", "right_eye")), key=lambda e: -e[0])); mid = eyes[:, :3].mean(0); eyes[:, :3] -= mid; out = {}
for k, f in (("teeth", q[on("teeth")]), ("gums", q[on("gums") & ~on("teeth")]), ("tongue", q[on("tongue")])): pv, pf, _ = compact(f); out["p_%s_v" % k] = (pv - mid).astype("f4"); out["p_%s_f" % k] = pf.astype("i4")
np.savez("%s/gnm_%s.npz" % (W, NAME), v=(sv - mid).astype("f4"), f=sf.astype("i4"), eye=eyes.astype("f4"), inner=(g["mouth_sock"] | g["eye_sockets"])[used], ear=g["ears"][used], used=used, **out); print("gnm_" + NAME, len(sv), "vertices", len(sf), "faces")
