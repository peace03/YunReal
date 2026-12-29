"""Outline error of finished heads against the marked outlines, in px of the picture, plus flipped faces and self-intersections. The same pose protocol for every head:
"cam" = the landmark pose of gnm_mv_eval.py, "fit" = the pose moved rigidly until outlines agree best (what is left is shape).
python -I outline_eval.py <face_source> <work> <gnm npz> <views json> <contours json> <out json> <picture dir or -> <head=cam name> .."""
import json, os, sys
import numpy as np
from scipy.optimize import least_squares
from scipy.spatial import cKDTree
from scipy.spatial.transform import Rotation as Ro

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gnm_vertex_fit as K  # noqa: E402

SRC, W, GNM, VJ, CJ, OUT, PIC = sys.argv[1:8]; gn = np.load(SRC + "/gnm/gnm_head.npz", allow_pickle=True); g = np.load(W + "/" + GNM); allow0 = K.groups(g, gn)[1]; C = json.load(open(CJ)); rep = {}
for a in sys.argv[8:]:
    name, cn = a.split("="); z = np.load("%s/%s.npz" % (W, name)); v = z["v"].astype("f8"); t = K.tri(z["f"]); n = K.normals(v, t); far = np.min([np.linalg.norm(v - q[:3], axis=1) for q in z["eye"]], 0) > 0.019; near = cKDTree(v[:len(g["v"])]).query(v, workers=-1)[1]; allow = {k: q[near] for k, q in allow0.items()}; rep[name] = {}
    for w in json.load(open(VJ)):
        c = K.camera("%s/cam_%s_%s.json" % (W, cn, w["name"])); L = C[w["name"]]; buf = K.depth(v, t, c)

        def dist(c, buf, full=False):
            e = K.contour(v, t, n, c, buf); r = {}
            for k, l in L.items(): r[k] = K.match(np.array(l["p"]), np.array(l["n"]), *e[:3], e[3] & allow[k][e[0][0][0]] & allow[k][e[0][1][0]], 40)
            return (r, e) if full else r

        d0, e = dist(c, buf, True); c1 = dict(c)
        for _ in range(3):  # rigid only
            Q, N_, T_ = [], [], []
            for k, l in L.items(): j, u, o = d0[k] if _ == 0 else d1[k]; h = j >= 0; P3 = [v[a[j[h]]] * (1 - s[j[h]])[:, None] + v[b[j[h]]] * s[j[h]][:, None] for a, b, s in e[0]]; Q.append(P3[0] * (1 - u[h])[:, None] + P3[1] * u[h][:, None]); N_.append(np.array(l["n"])[h]); T_.append(np.array(l["p"])[h])
            Q, N_, T_ = map(np.concatenate, (Q, N_, T_)); R, t0 = c1["R"], c1["t"]; mk = lambda q: dict(c1, R=Ro.from_rotvec(q[:3]).as_matrix() @ R, t=t0 + q[3:] * [0.1, 0.1, 1])
            q = least_squares(lambda q: np.r_[((K.project(Q, mk(q))[0] - T_) * N_).sum(1), q[:3] * 200, q[3:5] * 20, q[5] * 20], np.zeros(6), loss="soft_l1", x_scale=[0.02, 0.02, 0.02, 0.01, 0.01, 0.02]).x; c1 = mk(q); buf = K.depth(v, t, c1); d1, e = dist(c1, buf, True)
        st = lambda d: {k: [round(float(np.nanmean(np.abs(o))), 2), round(float(np.nanpercentile(np.abs(o), 95)), 2), int((j < 0).sum())] if (j >= 0).any() else None for k, (j, u, o) in d.items()}
        rep[name][w["name"]] = {"cam": st(d0), "fit": st(d1)}; print(name, w["name"], json.dumps(rep[name][w["name"]]))
        json.dump(dict(R=np.asarray(c1["R"]).tolist(), t=np.asarray(c1["t"]).tolist(), f=c1["f"], cx=c1["c"][0], cy=c1["c"][1], w=c1["w"], h=c1["h"], scale=2), open("%s/cam_%s_o_%s.json" % (W, name, w["name"]), "w"))
        if PIC != "-":
            from PIL import Image, ImageDraw
            im = Image.open(w["image"]).convert("RGB"); S = 3; im = im.resize((im.width * S, im.height * S), 3); d = ImageDraw.Draw(im); [d.line([tuple(x * S + 1.5) for x in s], fill=(255, 40, 40), width=2) for s in e[1][e[3] & far[e[0][0][0]]]]; [d.point(tuple(np.array(x) * S + 1.5 + o), fill=(0, 255, 0)) for l in L.values() for x in l["p"] for o in ((0, 0), (1, 0), (0, 1), (1, 1))]; im.save("%s/ol_%s_%s.png" % (PIC, name, w["name"]))
    a = v[t[:, 1]] - v[t[:, 0]]; fn = np.cross(a, v[t[:, 2]] - v[t[:, 0]]); rep[name]["flipped"] = int(((fn * n[t].sum(1)).sum(1) < 0).sum())
json.dump(rep, open(OUT, "w"))
