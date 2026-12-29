"""Landmark side of the likeness fit. MediaPipe FaceLandmarker runs locally; picture, landmarks and every number stay on this machine.
All files live in <work>. Needs mediapipe, scipy, pillow.
python -I gnm_align.py <work> <face_source> detect <picture> <out .npy>                 median over paddings of the 478 points, in px
                                            views                                        camera files k0..k9.json for the ten calibration renders
                                            map <head> <render dir>                      GNM surface point behind every landmark -> mp_gnm.npz
                                            pose <head> <landmarks> <out .json> <focal px> <w> <h> [bias .npy]   camera of a finished head
                                            loop <head> <landmarks> <camera .json> <render> <previous shift .npz | none> <out .npz>   errors, next shift
"""
import json, os, sys
import numpy as np
from PIL import Image

W, SRC, CMD = sys.argv[1:4]; A = sys.argv[4:]; P = lambda n: n if os.path.isabs(n) else os.path.join(W, n)
LIPS = [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 185, 40, 39, 37, 0, 267, 269, 270, 409, 78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 191, 80, 81, 82, 13, 312, 311, 310, 415]
GROUPS = {"pupils": [468, 473], "lids": [33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7, 263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373, 390, 249], "nose wings": [129, 358, 98, 327, 64, 294, 48, 278, 49, 279],
          "nose tip": [1, 4, 5, 19, 44, 274], "mouth corners": [61, 291], "jaw": [234, 93, 132, 58, 172, 136, 454, 323, 361, 288, 397, 365]}


def landmarks(im, pads=(0, 107, 200)):
    import mediapipe as mp
    from mediapipe.tasks import python as T
    from mediapipe.tasks.python import vision as V
    d = V.FaceLandmarker.create_from_options(V.FaceLandmarkerOptions(base_options=T.BaseOptions(model_asset_buffer=open(SRC + "/mediapipe/face_landmarker.task", "rb").read()), num_faces=1, min_face_detection_confidence=0.2)); out = []
    for p in pads:
        q = np.ascontiguousarray(np.pad(im, ((p, p), (p, p), (0, 0)), mode="edge")); r = d.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=q)); h, w = q.shape[:2]
        if r.face_landmarks: out.append(np.array([[a.x * w - p, a.y * h - p, a.z * w] for a in r.face_landmarks[0]]))
    return np.median(out, 0) if out else None


def surface(name):
    """The landmark positions on a finished head."""
    m = np.load(P("mp_gnm.npz")); used = np.load(P("gnm_%s.npz" % name.split("_")[0]))["used"]; inv = np.full(20000, -1); inv[used] = np.arange(len(used)); v = np.load(P(name + ".npz"))["v"].astype("f8")
    return (v[inv[m["ids"][:468]]] * m["bc"][:468][:, :, None]).sum(1), m["sd"][:468]


rgb = lambda n, s=None: np.asarray((lambda i: i if s is None or i.size == s else i.resize(s, 3))(Image.open(P(n)).convert("RGB")))
if CMD == "detect": L = landmarks(rgb(A[0]), (0, 107, 200, 320)); np.save(P(A[1]), L); print("points", L.shape)
if CMD == "views":
    for k in range(10):
        a, b = np.radians([(-24, -12, 0, 12, 24)[k % 5], (-10, 10)[k // 5]]); Y = np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]]); X = np.array([[1, 0, 0], [0, np.cos(b), -np.sin(b)], [0, np.sin(b), np.cos(b)]]); R = np.diag([1.0, -1, -1]) @ X @ Y
        json.dump(dict(R=R.tolist(), t=(np.array([0, 0, 0.55]) - R @ [0, -0.022, 0.0]).tolist(), f=1100, cx=320, cy=320, w=640, h=640), open(P("k%d.json" % k), "w"))
if CMD == "map":
    name, D = A; g = np.load(SRC + "/gnm/gnm_head.npz"); ext = g["vertex_groups"][[str(n) for n in g["vertex_group_names"]].index("skin_exterior")] > 0.5; b = np.load(P("gnm_%s.npz" % name.split("_")[0])); used = b["used"]; v = np.load(P(name + ".npz"))["v"][:len(used)].astype("f8")
    q = b["f"]; t = np.concatenate([q[:, :3], q[q[:, 3] >= 0][:, [0, 2, 3]]]); t = t[ext[used][t].all(1)]; H = np.full((10, 478, 3), np.nan); TI = np.zeros((10, 478), int); BC = np.zeros((10, 478, 3)); ar = lambda a, b, c: (b[..., 0] - a[..., 0]) * (c[..., 1] - a[..., 1]) - (b[..., 1] - a[..., 1]) * (c[..., 0] - a[..., 0])
    for k in range(10):
        c = json.load(open(P("k%d.json" % k))); l = landmarks(rgb("%s/%s_k%d.png" % (D, name, k)), (0,))
        if l is None: print("no face", k); continue
        p = v @ np.array(c["R"]).T + c["t"]; uv = p[:, :2] / p[:, 2:] * c["f"] + [c["cx"], c["cy"]]; T = uv[t]; Z = p[t][:, :, 2]; S = ar(T[:, 0], T[:, 1], T[:, 2]); vis = S < 0 if (S[Z.mean(1) < np.median(p[:, 2]) - 0.05] < 0).mean() > 0.5 else S > 0; U = np.unique(t[vis])
        for i in range(468):
            x = l[i, :2]; w = np.stack([ar(T[:, 1], T[:, 2], x[None]), ar(T[:, 2], T[:, 0], x[None]), ar(T[:, 0], T[:, 1], x[None])], 1) / S[:, None]; ins = np.where((w > -1e-4).all(1) & vis)[0]
            if len(ins): j = ins[np.argmin((w[ins] * Z[ins]).sum(1))]; bc = w[j]
            else:  # just outside the outline: the nearest visible vertex
                n = U[np.argmin(np.linalg.norm(uv[U] - x, axis=1) + 1e3 * np.maximum(p[U, 2] - p[U, 2].min() - 0.12, 0))]
                if np.linalg.norm(uv[n] - x) > 9: continue
                j = np.where((t == n).any(1) & vis)[0][0]; bc = (t[j] == n) * 1.0
            TI[k, i] = j; BC[k, i] = bc; H[k, i] = (v[t[j]] * bc[:, None]).sum(0)
    m = np.nanmedian(H, 0); d = np.linalg.norm(H - m, axis=2); best = np.nanargmin(np.where(np.isnan(d), 9, d), 0); s = np.nanmedian(d, 0); a = np.arange(478); ok = np.isfinite(m).all(1); np.savez(P("mp_gnm.npz"), ids=used[t[TI[best, a]]], bc=BC[best, a], sd=np.where(ok, s, 9), ok=ok); print("landmarks", ok.sum(), "scatter mm", np.quantile(s[ok] * 1e3, [0.25, 0.5, 0.75, 0.95]).round(2))
if CMD == "pose":
    from scipy.optimize import least_squares
    from scipy.spatial.transform import Rotation as Ro
    name, lm, out, f, w, h = A[:6]; f, w, h = float(f), int(w), int(h); X, sd = surface(name); L = np.load(P(lm))[:468, :2] + (np.load(P(A[6])) if len(A) > 6 else 0); use = np.ones(468, bool); use[LIPS] = False; use &= (sd < 0.003) & (L[:, 1] < h * 0.876); c = np.array([w / 2, h / 2])
    def pr(q): R = np.diag([1.0, -1, -1]) @ Ro.from_rotvec(q[:3]).as_matrix(); p = X @ R.T + q[3:]; return p[:, :2] / p[:, 2:] * f + c, R
    r = least_squares(lambda q: (pr(q)[0] - L)[use].ravel() / 2, [0, 0.14, 0, 0, 0.02, f * 0.145 / (0.61 * w)], loss="soft_l1"); uv, R = pr(r.x); e = np.linalg.norm(uv - L, axis=1); json.dump(dict(R=R.tolist(), t=r.x[3:].tolist(), f=f, cx=w / 2, cy=h / 2, w=w, h=h), open(P(out), "w")); print(name, "pose only, px: median %.2f mean %.2f" % (np.median(e[use]), e[use].mean()))
if CMD == "loop":
    name, lm, cam, img, prev, out = A; c = json.load(open(P(cam))); L = np.load(P(lm)); R, t = np.array(c["R"]), np.array(c["t"]); l = landmarks(rgb(img, (c["w"], c["h"]))); r = (l - L)[:, :2]; e = np.linalg.norm(r, axis=1); rep = {k: round(float(e[v].mean()), 2) for k, v in GROUPS.items()}; rep["all 468"] = round(float(e[:468].mean()), 2); print(json.dumps(rep)); json.dump(rep, open(P(out).replace(".npz", ".json"), "w"))
    X, sd = surface(name); X = X @ R.T + t; bias = l[:468, :2] - (X[:, :2] / X[:, 2:] * c["f"] + [c["cx"], c["cy"]]); bias[LIPS] = 0; bias *= np.minimum(1, 7 / np.maximum(np.linalg.norm(bias, axis=1), 1e-6))[:, None]; np.save(P(out).replace(".npz", "_bias.npy"), -bias)  # what the detector adds to the projected points
    use = np.ones(468, bool); use[LIPS] = False; use &= (sd < 0.006) & (L[:468, 1] < c["h"] * 0.9) & (L[:468, 1] > c["h"] * 0.305); s = np.c_[-0.8 * r[:468] * X[:, 2:] / c["f"] * 1e3, np.zeros(468)] @ R; s = s + (np.load(P(prev))["d"] if prev != "none" else 0); s *= np.minimum(1, 8 / np.maximum(np.linalg.norm(s, axis=1), 1e-6))[:, None]; np.savez(P(out), d=s, use=use)
