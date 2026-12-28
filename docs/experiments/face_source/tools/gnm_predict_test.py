"""Checks that GNM Head Prediction runs on this machine, with our own renders of invented heads only. It never opens another image:
the two inputs are named here. CPU only, no download, no window.
python -I gnm_predict_test.py <face_source> <work> <render dir> <name> [<name> ..]   (<render dir>/<name>_front.png and <work>/gnm_<name>.npz must exist)"""
import json, os, sys, time
import numpy as np
from PIL import Image

SRC, WORK, REN = sys.argv[1:4]; NAMES = sys.argv[4:]; sys.path.insert(0, SRC + "/gnm_prediction/src")
import psutil  # noqa: E402
from gnm.prediction.predictors import gmr, landmarks  # noqa: E402
from gnm.prediction.predictors.core import camera  # noqa: E402
from gnm.prediction.predictors.detectors import iterative_detector  # noqa: E402

P = SRC + "/gnm_prediction/"; mem = lambda: psutil.Process().memory_info().rss / 2 ** 30; out = {}
t = time.time(); lm = landmarks.LandmarkModel.from_custom_dir(P + "glr"); g = gmr.GMRModel.from_custom_dir(P + "gmr", signature="inference_with_camera_to_image"); print("load %.1f s, %.1f GB" % (time.time() - t, mem()))
z = np.load(SRC + "/gnm/gnm_head.npz"); skin = z["vertex_groups"][[str(n) for n in z["vertex_group_names"]].index("hockey_mask")] > 0.5
T, B = z["template_vertex_positions"], z["vertex_identity_basis"]; shape = lambda w: (T + np.tensordot(w, B, 1))[skin]
def fit(a, b):  # rigid, no scale
    A, C = a - a.mean(0), b - b.mean(0); U, _, V = np.linalg.svd(C.T @ A); R = U @ np.diag([1, 1, np.linalg.det(U @ V)]) @ V; return np.linalg.norm(A @ R.T - C, axis=1) * 1000
mean = np.mean([np.load(WORK + "/%s_identity.npy" % n) for n in NAMES], 0)
for n in NAMES:
    im = np.asarray(Image.open(REN + "/%s_front.png" % (n + "_bald")).convert("RGB")); h, w = im.shape[:2]
    t = time.time(); box = iterative_detector.IterativeDetector(model=lm).predict_from_image(im); L = lm.predict_from_image(im, roi=lm.roi_from_box(box[0])); t1 = time.time() - t
    f = 85.0 / 36.0 * h; K = camera.PinholeIntrinsics(camera_to_image=np.array([[[f, 0, w / 2], [0, f, h / 2], [0, 0, 1]]], 'f4')); t = time.time(); roi = g.roi_from_box(box[0]); p = g.predict_from_rois([im], [roi], camera_to_image=K.crop([roi])); t2 = time.time() - t
    true = np.load(WORK + "/%s_identity.npy" % n); e = fit(shape(p.identity[0]), shape(true)); e0 = fit(shape(0 * true), shape(true))
    out[n] = {"landmark_s": round(t1, 1), "gmr_s": round(t2, 1), "mean_mm": round(float(e.mean()), 2), "average_head_mm": round(float(e0.mean()), 2), "sigma_px": round(float(np.median(L.image_sigmas[0])), 2)}; print(n, out[n])
out["ram_gb"] = round(mem(), 1); json.dump(out, open(WORK + "/gmr_test.json", "w"), indent=1); print(out["ram_gb"], "GB")
