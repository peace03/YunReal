"""Poses a finished head in every view of gnm_multiview.py's views json, and measures the render with the same landmark detector as the picture.
python -I gnm_mv_eval.py <work> <face_source> pose <head> <views json> <mp_gnm.npz> <focal px> [use bias 0|1]     -> cam_<head>_<view>.json
python -I gnm_mv_eval.py <work> <face_source> measure <head> <views json> <mp_gnm.npz> <render dir>               -> err_<head>.json, bias_<head>_<view>.npy (landmarks), errors in px"""
import json, os, sys
import numpy as np

W, SRC, CMD, NAME, VJ, MAP = sys.argv[1:7]; HERE = os.path.dirname(os.path.abspath(__file__)); views = json.load(open(VJ)); m = np.load(MAP); used = np.load("%s/gnm_%s.npz" % (W, NAME.split("_")[0]))["used"]; inv = np.full(20000, -1); inv[used] = np.arange(len(used))
z = np.load("%s/%s.npz" % (W, NAME)); v = z["v"].astype("f8"); X = (v[inv[m["ids"][:468]]] * m["bc"][:468][:, :, None]).sum(1); sd = m["sd"][:468]; f = z["f"]; t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); n = np.zeros_like(v)
for k in range(3): np.add.at(n, t[:, k], fn)
n /= np.maximum(np.linalg.norm(n, axis=1), 1e-12)[:, None]; nl = n[inv[m["ids"][:468]]].mean(1); FL = np.diag([1.0, -1, -1])
GROUPS = {"eyes": [33, 133, 159, 145, 263, 362, 386, 374], "brows": [70, 63, 105, 66, 107, 46, 53, 52, 65, 55, 300, 293, 334, 296, 336, 276, 283, 282, 295, 285], "nose": [1, 4, 5, 6, 197, 195, 2, 98, 327, 129, 358], "mouth": [61, 291, 0, 17, 13, 14, 37, 267, 40, 270, 91, 321], "jaw": [234, 93, 132, 58, 172, 136, 150, 149, 152, 454, 323, 361, 288, 397, 365, 379, 378]}
OVALTOP = [10, 338, 297, 332, 284, 251, 21, 54, 103, 67, 109, 162, 389, 127]
if CMD == "pose":
    from scipy.optimize import least_squares
    from scipy.spatial.transform import Rotation as Ro
    F = float(sys.argv[7]); B = len(sys.argv) > 8 and sys.argv[8] == "1"
    for w in views:
        L = np.load(w["landmarks"])[:468, :2]; b = "%s/bias_%s_%s.npy" % (W, NAME, w["name"]); L = L + (np.load(b) if B and os.path.exists(b) else 0); from PIL import Image; wd, ht = Image.open(w["image"]).size; c = np.array([wd / 2, ht / 2]); yaw = np.radians({0: 0, 1: -66, -1: 66}[w["side"]]); q0 = np.r_[0, yaw, 0, 0, 0, F / 2100]
        for _ in range(3):
            R = Ro.from_rotvec(q0[:3]).as_matrix(); use = (nl @ R[2] > (0.12 if w["side"] else 0.0)) & (sd < 0.004); use[OVALTOP] = False
            def pr(q): p = X @ (FL @ Ro.from_rotvec(q[:3]).as_matrix()).T + q[3:]; return p[:, :2] / p[:, 2:] * F + c
            r = least_squares(lambda q: (pr(q) - L)[use].ravel() / 2, q0, loss="soft_l1", x_scale=np.r_[1, 1, 1, 0.1, 0.1, 1]); q0 = r.x
        R = FL @ Ro.from_rotvec(q0[:3]).as_matrix(); json.dump(dict(R=R.tolist(), t=q0[3:].tolist(), f=F, cx=c[0], cy=c[1], w=wd, h=ht, scale=2), open("%s/cam_%s_%s.json" % (W, NAME, w["name"]), "w")); print(NAME, w["name"], "pose px median %.2f" % np.median(np.linalg.norm(pr(q0) - L, axis=1)[use]), "yaw", Ro.from_rotvec(q0[:3]).as_euler("yxz", degrees=True).round(1).tolist())
if CMD == "measure":
    from PIL import Image
    src = open(HERE + "/gnm_align.py", encoding="utf8").read().split("rgb = lambda")[0]; av = sys.argv; sys.argv = ["x", W, SRC, "none"]; exec(src.split("GROUPS = ")[0] + "\n" + src[src.index("def landmarks"):]); sys.argv = av  # the detector wrapper
    mv = open(HERE + "/gnm_multiview.py", encoding="utf8").read(); exec("from scipy.ndimage import gaussian_filter1d\n" + mv[mv.index("def outline"):mv.index("for v in views:")]); rep = {}
    for w in views:
        c = json.load(open("%s/cam_%s_%s.json" % (W, NAME, w["name"]))); im = Image.open("%s/%s_cam_%s_%s.png" % (sys.argv[7], NAME, NAME, w["name"])).convert("RGB"); big = np.asarray(im.resize((c["w"] * 3, c["h"] * 3), 3)); l = landmarks(big, (0, 150, 300, 450)); L = np.load(w["landmarks"]); l = None if l is None else l / 3
        if l is None: print(NAME, w["name"], "no face found"); continue
        R, T = np.array(c["R"]), np.array(c["t"]); p = X @ R.T + T; uv = p[:, :2] / p[:, 2:] * c["f"] + [c["cx"], c["cy"]]
        use = (nl @ (-R[2]) > 0.12) if w["side"] else np.ones(468, bool); use[OVALTOP] = False; e = np.linalg.norm((l - L)[:468, :2], axis=1); d = {k: round(float(e[[i for i in g if use[i]]].mean()), 2) for k, g in GROUPS.items() if any(use[i] for i in g)}; d["all"] = round(float(e[use].mean()), 2)
        if w["side"]:
            tmp = "%s/_o.png" % W; im.resize((c["w"], c["h"]), 1).save(tmp); a, b = outline(w), outline(dict(w, image=tmp)); q = np.abs(a[:, 0] - b[:, 0]); d["outline"] = round(float(np.nanmean(q)), 2); os.remove(tmp)
        bias = (uv - l[:468, :2]); bias *= np.minimum(1, 10 / np.maximum(np.linalg.norm(bias, axis=1), 1e-6))[:, None]; np.save("%s/bias_%s_%s.npy" % (W, NAME, w["name"]), bias); np.save("%s/det_%s_%s.npy" % (W, NAME, w["name"]), l); rep[w["name"]] = d; print(NAME, w["name"], json.dumps(d))
    json.dump(rep, open("%s/err_%s.json" % (W, NAME), "w"))
