"""MediaPipe FaceLandmarker (local) and the outline of a side view. The model file is <face_source>/mediapipe/face_landmarker.task.
python -I landmarks.py <work> <face_source> detect <picture> <out .npy>     median over paddings of the 478 points, in px
                                            views                            camera files k0..k9.json for ten calibration renders
                                            map <head> <render dir>          GNM surface point behind every landmark, from those renders -> mp_gnm.npz"""
import json, os, sys
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter1d


def landmarks(im, src, pads=(0, 107, 200)):
    import mediapipe as mp
    from mediapipe.tasks import python as T
    from mediapipe.tasks.python import vision as V
    d = V.FaceLandmarker.create_from_options(V.FaceLandmarkerOptions(base_options=T.BaseOptions(model_asset_buffer=open(src + "/mediapipe/face_landmarker.task", "rb").read()), num_faces=1, min_face_detection_confidence=0.2)); out = []
    for p in pads:
        q = np.ascontiguousarray(np.pad(im, ((p, p), (p, p), (0, 0)), mode="edge")); r = d.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=q)); h, w = q.shape[:2]
        if r.face_landmarks: out.append(np.array([[a.x * w - p, a.y * h - p, a.z * w] for a in r.face_landmarks[0]]))
    return np.median(out, 0) if out else None


def outline(v):
    """Edge of the face against the plain backdrop, one x per row (px), from the free side."""
    a = np.asarray(Image.open(v["image"]).convert("RGB")).astype("f8"); y0, y1 = v["rows"]; s = v["side"]; bg = np.median(a[y0:y1, :12] if s > 0 else a[y0:y1, -12:], axis=(0, 1)); d = np.linalg.norm(a - bg, axis=2); x = []
    for y in range(y0, y1):
        r = d[y] if s > 0 else d[y, ::-1]; h = 0.5 * np.median(r[(i := int(np.argmax(r > 45))):i + 12]); j = np.argmax(r > h); x.append(j - (r[j] - h) / max(r[j] - r[j - 1], 1e-6) if j else np.nan)
    x = np.array(x); x = x if s > 0 else a.shape[1] - 1 - x; return np.stack([x, np.arange(y0, y1)], 1)


def main():
    W, SRC, CMD = sys.argv[1:4]; A = sys.argv[4:]; P = lambda n: n if os.path.isabs(n) else os.path.join(W, n)
    rgb = lambda n, s=None: np.asarray((lambda i: i if s is None or i.size == s else i.resize(s, 3))(Image.open(P(n)).convert("RGB")))
    if CMD == "detect": L = landmarks(rgb(A[0]), SRC, (0, 107, 200, 320)); np.save(P(A[1]), L); print("points", L.shape)
    if CMD == "views":
        for k in range(10):
            a, b = np.radians([(-24, -12, 0, 12, 24)[k % 5], (-10, 10)[k // 5]]); Y = np.array([[np.cos(a), 0, np.sin(a)], [0, 1, 0], [-np.sin(a), 0, np.cos(a)]]); X = np.array([[1, 0, 0], [0, np.cos(b), -np.sin(b)], [0, np.sin(b), np.cos(b)]]); R = np.diag([1.0, -1, -1]) @ X @ Y
            json.dump(dict(R=R.tolist(), t=(np.array([0, 0, 0.55]) - R @ [0, -0.022, 0.0]).tolist(), f=1100, cx=320, cy=320, w=640, h=640), open(P("k%d.json" % k), "w"))
    if CMD == "map":
        name, D = A; g = np.load(SRC + "/gnm/gnm_head.npz"); ext = g["vertex_groups"][[str(n) for n in g["vertex_group_names"]].index("skin_exterior")] > 0.5; b = np.load(P("gnm_%s.npz" % name.split("_")[0])); used = b["used"]; v = np.load(P(name + ".npz"))["v"][:len(used)].astype("f8")
        q = b["f"]; t = np.concatenate([q[:, :3], q[q[:, 3] >= 0][:, [0, 2, 3]]]); t = t[ext[used][t].all(1)]; H = np.full((10, 478, 3), np.nan); TI = np.zeros((10, 478), int); BC = np.zeros((10, 478, 3)); ar = lambda a, b, c: (b[..., 0] - a[..., 0]) * (c[..., 1] - a[..., 1]) - (b[..., 1] - a[..., 1]) * (c[..., 0] - a[..., 0])
        for k in range(10):
            c = json.load(open(P("k%d.json" % k))); l = landmarks(rgb("%s/%s_k%d.png" % (D, name, k)), SRC, (0,))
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


if __name__ == "__main__": main()
