"""Surface normals of a head in a picture with DAViD (Microsoft, code and weights MIT, trained on synthetic people only), averaged over crops and a mirrored copy.
Pictures and results stay local. python -I normals_david.py <normal .onnx> <picture> <out .npy> [x0,y0,x1,y1 crop px ...]
out: (h, w, 4): normal in camera axes (x right, y up, z to the viewer) at the size of the picture, weight 0 outside every crop"""
import sys
import numpy as np
import onnxruntime as ort
from PIL import Image

S = ort.InferenceSession(sys.argv[1], providers=["CPUExecutionProvider"]); a = np.asarray(Image.open(sys.argv[2]).convert("RGB")); h, w = a.shape[:2]; out = np.zeros((h, w, 4)); unit = lambda n: n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)


def run(q):  # q: square RGB uint8
    x = np.asarray(Image.fromarray(q).resize((512, 512), 3)).astype("f4")[..., ::-1] / 255; n = S.run(None, {S.get_inputs()[0].name: x.transpose(2, 0, 1)[None].copy()})[0]; return np.squeeze(n).transpose(1, 2, 0)


from scipy.ndimage import gaussian_filter
for c, b in enumerate([[int(float(c)) for c in s.split(",")] for s in sys.argv[4:]] or [[0, 0, w, h]]):  # the first crop sets the wide form, later (closer) ones only add detail: a close crop has a cast of its own
    x0, y0, x1, y1 = b; s = max(x1 - x0, y1 - y0); cx, cy = (x0 + x1) // 2, (y0 + y1) // 2; X, Y = np.arange(cx - s // 2, cx - s // 2 + s), np.arange(cy - s // 2, cy - s // 2 + s); q = a[np.clip(Y, 0, h - 1)][:, np.clip(X, 0, w - 1)]
    n = run(q); m = run(q[:, ::-1])[:, ::-1] * [-1, 1, 1]; n = unit(n + m); n = unit(np.stack([np.asarray(Image.fromarray(n[..., k].astype("f4")).resize((s, s), 3)) for k in range(3)], -1)); okx, oky = (X >= 0) & (X < w), (Y >= 0) & (Y < h); I = np.ix_(Y[oky], X[okx]); J = np.ix_(oky, okx)
    if c == 0: out[I] = np.concatenate([n, np.ones((s, s, 1))], -1)[J]; continue
    t = np.linspace(-1, 1, s); e = np.clip((1 - np.abs(t)) / 0.3, 0, 1); g = (e[:, None] * e[None])[..., None]; sg = (s / 14, s / 14, 0); d = n - gaussian_filter(n, sg, mode="nearest"); old = out[I][..., :3].copy(); full = np.zeros((s, s, 3)); full[J] = old; low = gaussian_filter(full, sg, mode="nearest"); mix = unit(full + g * (low + d - full)); out[I] = np.concatenate([mix, np.ones((s, s, 1))], -1)[J]
np.save(sys.argv[3], out.astype("f4")); print(sys.argv[3], "mean", out[h // 3:h // 2, w // 3:w // 2, :3].mean((0, 1)).round(2))
