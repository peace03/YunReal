"""Where the three pictures contradict each other: signed distance (px, outwards positive) of the jointly solved mesh to every marked line, in the poses of the solver, along each line in twelve parts.
A part that stays off in one view while the others fit is a contradiction. python -I view_conflict.py <face_source> <work> <gnm npz of the start> <name> <contours json>"""
import json, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gnm_vertex_fit as K  # noqa: E402

SRC, W, GNM, NAME, CJ = sys.argv[1:6]; g = np.load(W + "/" + GNM); allow = K.groups(g, np.load(SRC + "/gnm/gnm_head.npz", allow_pickle=True))[1]; t = K.tri(g["f"]); X = np.load("%s/gnm_%s_dbg.npz" % (W, NAME))["X"]; n = K.normals(X, t)
for w, L in json.load(open(CJ)).items():
    c = K.camera("%s/cam_%s_s_%s.json" % (W, NAME, w)); e = K.contour(X, t, n, c, K.depth(X, t, c))
    for k, l in L.items():
        p, m = np.array(l["p"]), np.array(l["n"]); o = K.match(p, m, *e[:3], e[3] & allow[k][e[0][0][0]] & allow[k][e[0][1][0]], 30)[2]; q = [i for i in np.array_split(np.arange(len(p)), 12) if len(i) and np.isfinite(o[i]).any()]; print(w, k, "mean %.2f |" % np.nanmean(np.abs(o)), " ".join("y%d:%+.1f" % (p[i, 1].mean(), np.nanmean(o[i])) for i in q))
