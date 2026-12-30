"""Sheet over the inner corner of the eye (white running out into pink), plain numpy: shading_skin.py draws it, mesh_check.py tests it. It is built from the lid lines and the skin of the head it is given, so it closes with the lids."""
import numpy as np


def corner_sheet(z, i, q):
    """z: head npz, i: eye, q: reach over the ball, sag of the lower edge, white end, pink end (mm)."""
    c, r = z["eye"][i][:3].astype("f8"), float(z["eye"][i][3]); s = np.sign(c[0]); k0 = z["lm"][42 if s > 0 else 39]; mm = z["margin%d" % i]; up = z["upper%d" % i].astype("f8"); up = up[np.argsort(np.abs(up[:, 0]))]; x0 = abs(k0[0]); x1 = np.abs(mm[:, 0]).min() + q[0] * 1e-3; lo = mm[mm[:, 1] < c[1]]; lo = lo[np.argsort(np.abs(lo[:, 0]))]; e = np.array([np.interp(x1, np.abs(lo[:, 0]), lo[:, j]) for j in range(3)])
    n, m = 60, 28; t = np.linspace(0, 1, n); x = x0 + (x1 - x0) * t; yu = np.interp(x, np.abs(up[:, 0]), up[:, 1]); yl = k0[1] + (e[1] - k0[1]) * t - q[1] * 1e-3 * np.sin(np.pi * t); yu = yl + (yu - yl) * (float(z["lid_open"][i]) if "lid_open" in z else 1.0); yu = np.maximum(yu, yl + 5e-5);  # lid_open: 1 at rest, 0 shut
    w = np.linspace(0, 1, m); X = np.repeat(x[:, None], m, 1); Y = yl[:, None] * (1 - w) + yu[:, None] * w
    sk = z["v"].astype("f8"); sk = np.r_[sk[(np.abs(sk[:, 0] * s - x0 - 0.004) < 0.008) & (np.abs(sk[:, 1] - k0[1]) < 0.009) & (sk[:, 2] > k0[2] - 0.006)], mm + [0, 0, 0.0004]]; d2 = (X.reshape(-1, 1) * s - sk[None, :, 0]) ** 2 + (Y.reshape(-1, 1) - sk[None, :, 1]) ** 2
    lid = np.where(d2 < 0.00045 ** 2, sk[None, :, 2], -1).max(1).reshape(n, m); ball = c[2] + np.sqrt(np.maximum(r * r - (X * s - c[0]) ** 2 - (Y - c[1]) ** 2, 0)); base = np.maximum(lid, ball) + 0.00012; Z = base.copy()
    for _ in range(1500): p = np.pad(Z, 1, "edge"); Z = np.maximum(base, 0.25 * (p[2:, 1:-1] + p[:-2, 1:-1] + p[1:-1, 2:] + p[1:-1, :-2]))  # smooth hull over the tissue behind it
    for _ in range(20): p = np.pad(Z, 1, "edge"); Z = 0.25 * (p[2:, 1:-1] + p[:-2, 1:-1] + p[1:-1, 2:] + p[1:-1, :-2])
    v = np.stack([X * s, Y, Z], -1).reshape(-1, 3); a = np.arange(n * m).reshape(n, m); f = np.stack([a[:-1, :-1], a[1:, :-1], a[1:, 1:], a[:-1, 1:]], -1).reshape(-1, 4); f = f[:, ::-1] if s < 0 else f
    return v, f, X, Z, x, yl, x0, x1
