"""Fixed similarity score between a set of pictures and matched renders of a head. Definition, anchors and results stay local (loop_scores.md); this file holds the method only.
python -I similarity.py light <work> <views json> <basis json> <head> <cam prefix>   non-negative light weights on the skin -> rig_<view>.json; then scaled by the median skin luminance ratio of the first head and locked
python -I similarity.py score <work> <views json> <head> [out json] [maps dir]                 f/<head>_rig_<view>.png against the pictures
python -I similarity.py calib <work> <views json> <out json>                             the picture against damaged copies of itself
<work>/dl: seg.tflite (MediaPipe selfie multiclass, Apache-2.0), dino.onnx (DINOv2 small, Apache-2.0); FLIP (BSD-3) has no weights. face_landmarker.task in <work>.
Parts, each 0..100: ssim (3 scales, luminance), flip, deep (DINOv2 patch features), tone (low-pass colour), outline (head and hair areas), marks (478 landmarks).
100 = no farther from the picture than copies nobody can tell apart (JPEG 75, half a pixel aside, noise of 4 levels; the farthest of the three, per part and view). For ssim, flip and deep 0 = the picture with every area painted flat in its own mean colour."""
import json, os, sys

import cv2
import numpy as np
from scipy.ndimage import binary_dilation, binary_erosion, distance_transform_edt, gaussian_filter as gf

CMD, W = sys.argv[1:3]; V = json.load(open(sys.argv[3])); IMG = lambda p: cv2.cvtColor(cv2.imread(p, cv2.IMREAD_UNCHANGED), cv2.COLOR_BGR2RGB if cv2.imread(p).shape[2] == 3 else cv2.COLOR_BGRA2RGB)
WEIGHT = {"ssim": 0.20, "flip": 0.15, "deep": 0.20, "tone": 0.15, "outline": 0.15, "marks": 0.15}; VIEW = {"front": 0.5, "left": 0.25, "right": 0.25}; HAIR = 0.25  # share of the hair in the pixel parts
lin = lambda a: np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
import mediapipe as mp
from mediapipe.tasks.python import BaseOptions, vision
SEG = vision.ImageSegmenter.create_from_options(vision.ImageSegmenterOptions(base_options=BaseOptions(model_asset_buffer=open(W + "/dl/seg.tflite", "rb").read()), output_category_mask=False, output_confidence_masks=True))
FL = vision.FaceLandmarker.create_from_options(vision.FaceLandmarkerOptions(base_options=BaseOptions(model_asset_buffer=open(W + "/face_landmarker.task", "rb").read()), min_face_detection_confidence=0.1, min_face_presence_confidence=0.1))


def segment(a):
    """classes: 0 background 1 hair 2 body skin 3 face skin 4 clothes 5 other; read on a square crop around the head, both scales averaged"""
    h, w = a.shape[:2]; out = np.zeros((h, w, 6))
    for y0, s in ((20, w), (60, 480)):
        q = np.pad(a, ((0, 0), (0, max(0, s - w)), (0, 0)), mode="edge")[y0:y0 + s, :s]; r = SEG.segment(mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(cv2.resize(q, (512, 512), interpolation=cv2.INTER_CUBIC))))
        m = np.stack([cv2.resize(np.squeeze(c.numpy_view()), (s, s), interpolation=cv2.INTER_LINEAR) for c in r.confidence_masks], -1); e = min(h, y0 + s); out[y0:e, :min(s, w)] += m[:e - y0, :min(s, w)]
    return out.argmax(-1) * (out.sum(-1) > 0)


def marks(a, box):
    x0, y0, s = box; r = FL.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(cv2.resize(a[y0:y0 + s, x0:x0 + s], (768, 768), interpolation=cv2.INTER_CUBIC))))
    return np.array([[p.x * s + x0, p.y * s + y0] for p in r.face_landmarks[0]]) if r.face_landmarks else None


def lab(a): return cv2.cvtColor((a / 255).astype("f4"), cv2.COLOR_RGB2LAB).astype("f8")


def de00(p, q):
    L1, a1, b1 = np.moveaxis(p, -1, 0); L2, a2, b2 = np.moveaxis(q, -1, 0); C = 0.5 * (np.hypot(a1, b1) + np.hypot(a2, b2)); g = 0.5 * (1 - np.sqrt(C ** 7 / (C ** 7 + 25.0 ** 7))); a1, a2 = a1 * (1 + g), a2 * (1 + g); c1, c2 = np.hypot(a1, b1), np.hypot(a2, b2); h1, h2 = np.degrees(np.arctan2(b1, a1)) % 360, np.degrees(np.arctan2(b2, a2)) % 360
    dh = (h2 - h1 + 180) % 360 - 180; H = (h1 + dh / 2) % 360; dH = 2 * np.sqrt(c1 * c2) * np.sin(np.radians(dh / 2)); L, C = 0.5 * (L1 + L2), 0.5 * (c1 + c2); R = lambda x: np.cos(np.radians(x))
    T = 1 - 0.17 * R(H - 30) + 0.24 * R(2 * H) + 0.32 * R(3 * H + 6) - 0.20 * R(4 * H - 63); SL = 1 + 0.015 * (L - 50) ** 2 / np.sqrt(20 + (L - 50) ** 2); SC, SH = 1 + 0.045 * C, 1 + 0.015 * C * T; RT = -2 * np.sqrt(C ** 7 / (C ** 7 + 25.0 ** 7)) * np.sin(np.radians(60 * np.exp(-((H - 275) / 25) ** 2)))
    x, y, k = (L2 - L1) / SL, (c2 - c1) / SC, dH / SH; return np.sqrt(np.maximum(x * x + y * y + k * k + RT * y * k, 0))


def ssim(a, b):
    out = np.zeros(a.shape[:2]); g = lambda q: cv2.cvtColor(q.astype("f4"), cv2.COLOR_RGB2GRAY).astype("f8"); x, y = g(a), g(b)
    for k in (1, 2, 4):
        s = 1.5 * k; X, Y = (gf(q, 0.5 * k) if k > 1 else q for q in (x, y)); mx, my = gf(X, s), gf(Y, s); vx, vy, c = gf(X * X, s) - mx * mx, gf(Y * Y, s) - my * my, gf(X * Y, s) - mx * my
        out += ((2 * mx * my + 6.5025) * (2 * c + 58.5225) / ((mx * mx + my * my + 6.5025) * (vx + vy + 58.5225))) / 3
    return out


NET = None


def deep(a, box):
    global NET
    if NET is None: import onnxruntime as ort; o = ort.SessionOptions(); o.intra_op_num_threads = 8; NET = ort.InferenceSession(W + "/dl/dino.onnx", o)
    x0, y0, s = box; q = cv2.resize(a[y0:y0 + s, x0:x0 + s], (518, 518), interpolation=cv2.INTER_CUBIC) / 255.0; q = ((q - [0.485, 0.456, 0.406]) / [0.229, 0.224, 0.225]).transpose(2, 0, 1)[None].astype("f4")
    t = NET.run(None, {"pixel_values": q})[0][0, 1:]; return (t / np.linalg.norm(t, axis=1, keepdims=True)).reshape(37, 37, -1)


def flipmap(a, b):
    import flip_evaluator as fe; return fe.evaluate((a / 255).astype("f4"), (b / 255).astype("f4"), "LDR", inputsRGB=True, applyMagma=False, computeMeanError=False, parameters={"ppd": 40})[0].squeeze()


sh = lambda a, dx, dy: cv2.warpAffine(a, np.float32([[1, 0, dx], [0, 1, dy]]), a.shape[1::-1], flags=cv2.INTER_CUBIC, borderMode=cv2.BORDER_REPLICATE)
jpg = lambda a, q: cv2.imdecode(cv2.imencode(".jpg", a, [1, q])[1], 1)
SAME = [lambda a: jpg(a, 75), lambda a: sh(a, 0.5, 0), lambda a: np.clip(a + np.random.default_rng(0).normal(0, 4, a.shape), 0, 255).astype("u1")]


class Ref:
    """Everything that depends on the picture alone: areas, regions, flat copy, distances of the flat copy."""
    def __init__(s, v):
        s.name = v["name"]; s.a = IMG(v["image"]); h, w = s.a.shape[:2]; s.box = (0, 40, min(w, 447)); lm = np.load(v["landmarks"])[:, :2]; s.seg = segment(s.a); yy, xx = np.mgrid[:h, :w]
        poly = lambda ids, grow: (lambda m: binary_dilation(m > 0, iterations=grow) if grow else m > 0)(cv2.fillConvexPoly(np.zeros((h, w), "u1"), cv2.convexHull(lm[ids].astype("i4")), 1)); chin = lm[152, 1]; body = yy > chin + 3
        s.face = ((s.seg == 3) | poly([10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149, 150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109], 0) & (s.seg != 1) & (s.seg != 0)) & ~body; s.hair = s.seg == 1; s.head = s.face | s.hair
        E = [[33, 7, 163, 144, 145, 153, 154, 155, 133, 173, 157, 158, 159, 160, 161, 246], [263, 249, 390, 373, 374, 380, 381, 382, 362, 398, 384, 385, 386, 387, 388, 466]]; B = [[46, 53, 52, 65, 55, 107, 66, 105, 63, 70], [276, 283, 282, 295, 285, 336, 296, 334, 293, 300]]; near = [0, 1] if s.name == "front" else [1] if s.name == "left" else [0]
        eye = np.any([poly(E[i], 4) for i in near], 0); U = [[33, 7, 163, 144, 145, 153, 154, 155, 133, 243, 112, 26, 22, 23, 24, 110, 25, 130], [263, 249, 390, 373, 374, 380, 381, 382, 362, 463, 341, 256, 252, 253, 254, 339, 255, 359]]; R = {"eyes": eye, "brows": np.any([poly(B[i], 3) for i in near], 0), "under_eye": np.any([poly(U[i], 3) for i in near], 0) & ~eye}
        R["nose"] = poly([168, 193, 417, 122, 351, 196, 419, 3, 248, 236, 456, 198, 420, 209, 429, 49, 279, 48, 278, 64, 294, 98, 327, 97, 326, 2, 1, 4], 2); R["lips"] = poly([61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 409, 270, 269, 267, 0, 37, 39, 40, 185], 3); used = np.any(list(R.values()), 0); d = distance_transform_edt(s.face | (yy < chin - 45)); R["jaw"] = s.face & (d < 14) & (yy > lm[1, 1]) & ~used; R["skin"] = s.face & ~used & ~R["jaw"]; R["hair"] = s.hair; s.R = {k: m & (s.head) for k, m in R.items()}
        s.flat = s.a.astype("f8").copy()
        for m in (s.face, s.hair, ~s.head): s.flat[m] = s.a[m].mean(0)
        s.w = np.where(s.face, (1 - HAIR) / max(s.face.sum(), 1), 0) + np.where(s.hair, HAIR / max(s.hair.sum(), 1), 0); s.lm = marks(s.a, s.box); s.iod = np.linalg.norm(np.load(v["landmarks"])[33] - np.load(v["landmarks"])[263]); s.feat = deep(s.a, s.box); s.zero = s.dist(s.flat.astype("u1")); s.zero = {k: (s.w * m).sum() for k, m in s.zero.items() if k != "tone"}; s.top = {}
        q = [s.score(f(s.a))[0] for f in SAME]; s.top = {k: min(p[k] for p in q) for k in WEIGHT}

    def dist(s, b):
        g = 1 - (deep(b, s.box) * s.feat).sum(-1); x0, y0, n = s.box; D = np.zeros(s.a.shape[:2]); q = cv2.resize(g.astype("f4"), (n, n), interpolation=cv2.INTER_LINEAR); e = min(D.shape[0], y0 + n); D[y0:e, x0:x0 + n] = q[:e - y0]
        return {"ssim": 1 - ssim(s.a, b), "flip": flipmap(s.a, b), "deep": np.maximum(D, 0), "tone": de00(np.stack([gf(lab(s.a)[..., k], 3) for k in range(3)], -1), np.stack([gf(lab(b)[..., k], 3) for k in range(3)], -1))}

    def cal(s, P): return {k: min(100.0, 100 * v / s.top[k]) if k in s.top else v for k, v in P.items()}

    def score(s, b, maps=None):
        """b: render on the background of the picture"""
        D = s.dist(b); part = lambda k, m: float(np.clip(1 - (m * D[k]).sum() / (s.zero[k] if k != "tone" else 20.0), 0, 1)) * 100  # tone: 0 at a mean distance of 20 dE2000
        P = {k: part(k, s.w) for k in ("ssim", "flip", "deep", "tone")}; g = segment(b); iou = lambda p, q: (p & q).sum() / max((p | q).sum(), 1); top = np.zeros(s.a.shape[:2], bool); top[:int(np.where(s.hair.any(1))[0].max()) + 6] = True; P["outline"] = 100 * float(0.5 * iou(s.head, ((g == 1) | (g == 3)) & top & (s.head | (g == 1) | ~np.pad(s.seg == 2, 0))) + 0.5 * iou(s.hair, (g == 1) & top))
        lm = marks(b, s.box); P["marks"] = 100 * float(np.clip(1 - np.linalg.norm(lm - s.lm, axis=1).mean() / (0.10 * s.iod), 0, 1)) if lm is not None and s.lm is not None else 0.0
        R = {k: round(float(np.mean([part(q, m / max(m.sum(), 1)) for q in ("ssim", "flip", "deep", "tone")])) if not s.top else float(np.mean(list(s.cal({q: part(q, m / max(m.sum(), 1)) for q in ("ssim", "flip", "deep", "tone")}).values()))), 1) for k, m in s.R.items() if m.sum() > 30}
        if maps: cv2.imwrite("%s_%s.png" % (maps, s.name), np.hstack([cv2.cvtColor(q.astype("u1"), cv2.COLOR_RGB2BGR) for q in (s.a, b)] + [cv2.applyColorMap((255 * np.clip(D[k] / t, 0, 1) * (s.w > 0)).astype("u1"), cv2.COLORMAP_INFERNO) for k, t in (("flip", 0.6), ("tone", 25), ("deep", 1))]))
        P = s.cal(P); P["total"] = sum(WEIGHT[k] * P[k] for k in WEIGHT); return {k: round(v, 2) for k, v in P.items()}, R


def onto(r, path):
    """render with alpha, area-averaged to the size of the picture, over the picture's own plain background colour"""
    q = cv2.imread(path, cv2.IMREAD_UNCHANGED).astype("f8"); a = q[..., 3:] / 255; bg = np.median(r.a[:60], (0, 1)); c = lin(q[..., 2::-1] / 255) * a + lin(bg / 255.0) * (1 - a); c = cv2.resize(c, (r.a.shape[1], r.a.shape[0]), interpolation=cv2.INTER_AREA); return (255 * np.where(c <= 0.0031308, c * 12.92, 1.055 * np.maximum(c, 1e-9) ** (1 / 2.4) - 0.055) + 0.5).clip(0, 255).astype("u1")


def total(rep):
    t = {k: round(sum(VIEW[n] * rep[n][0][k] for n in rep), 2) for k in [*WEIGHT, "total"]}; reg = sorted({k for n in rep for k in rep[n][1]}); return {"total": t.pop("total"), "parts": t, "regions": {k: round(sum(VIEW[n] * rep[n][1][k] for n in rep if k in rep[n][1]) / sum(VIEW[n] for n in rep if k in rep[n][1]), 1) for k in reg}, "views": {n: rep[n][0] for n in rep}, "view_regions": {n: rep[n][1] for n in rep}}


if CMD == "light":
    from scipy.optimize import nnls
    B, head, cam = json.load(open(sys.argv[4])), *sys.argv[5:7]
    for v in V:
        r = Ref(v); A = []; n = v["name"]
        for k in range(len(B) + 1): q = np.load("%s/f/%s_bs_%s_%02d.npy" % (W, head, n, k)); al = q[..., 3]; A.append(q[..., :3].astype("f8") @ [0.2126, 0.7152, 0.0722])
        m = binary_erosion(r.R["skin"] | r.R["nose"] | r.R["jaw"], iterations=3) & binary_erosion(al > 0.99, iterations=3); y = gf(lin(r.a / 255.0) @ [0.2126, 0.7152, 0.0722], 2)[m]; X = np.stack([gf(q, 2)[m] for q in A], 1); reg = 0.03 * np.sqrt((X ** 2).sum() / X.shape[1]) * np.eye(X.shape[1]); x, _ = nnls(np.r_[X / y[:, None], reg / y.mean()], np.r_[np.ones(len(y)), np.zeros(X.shape[1])])
        print(n, "relative residual %.3f" % np.std(X @ x / y), x.round(2).tolist()); c = json.load(open("%s/%s_%s.json" % (W, cam, n))); c["scale"] = 2; c["rig"] = {"world": float(x[0]), "lights": [[*b, 1.2, 0.5, 26 * float(q)] for b, q in zip(B, x[1:]) if q > 1e-3]}; json.dump(c, open("%s/rig_%s.json" % (W, n), "w"))
elif CMD == "score":
    head = sys.argv[4]; rep = {}
    for v in V: r = Ref(v); rep[v["name"]] = r.score(onto(r, "%s/f/%s_rig_%s.png" % (W, head, v["name"])), sys.argv[6] + "/" + head if len(sys.argv) > 6 else None)
    t = total(rep); len(sys.argv) > 5 and json.dump(t, open(sys.argv[5], "w"), indent=1); print(head, t["total"], t["parts"], "\n  ", t["regions"], "\n  ", {n: q["total"] for n, q in t["views"].items()})
elif CMD == "calib":
    out = {}; RR = [Ref(v) for v in V]
    for k, f in {"same": lambda a: a, "jpeg75": lambda a: jpg(a, 75), "shift 0.5 px": lambda a: sh(a, 0.5, 0), "shift 1 px": lambda a: sh(a, 1, 0), "shift 2 px": lambda a: sh(a, 1.4, 1.4), "blur 1 px": lambda a: cv2.GaussianBlur(a, (0, 0), 1), "exposure +10 %": lambda a: np.clip(a * 1.045, 0, 255).astype("u1"), "warmer": lambda a: np.clip(a * [1.03, 1, 0.95], 0, 255).astype("u1"), "noise 4": SAME[2], "mirrored": None, "flat": None}.items():
        rep = {r.name: r.score(r.flat.astype("u1") if k == "flat" else cv2.flip(r.a, 1) if k == "mirrored" and r.name == "front" else cv2.resize(cv2.flip(RR[2 - i].a, 1), r.a.shape[1::-1]) if k == "mirrored" else f(r.a)) for i, r in enumerate(RR)}; out[k] = total(rep); print("%-16s" % k, out[k]["total"], out[k]["parts"], flush=True)
    json.dump(out, open(sys.argv[4], "w"), indent=1)
