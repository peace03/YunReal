"""Procedural short bob on a sculpted head: strands follow a parting and gravity over the skull, then are gathered into
large locks, small locks and loose hairs (that order). python -I groom.py <work> <in> <out> [params.json or {..}]"""
import json, sys
import numpy as np
from scipy.spatial import cKDTree

WORK, IN, OUT = sys.argv[1:4]
P = {"n": 52000, "part_x": 0.012, "end_y": -0.098, "seed": 11, "big": 190, "small": 2600, "fly": 0.035, "bang_end": 0.021, "volume": 1.0}
if len(sys.argv) > 4: P.update(json.loads(sys.argv[4]) if sys.argv[4].startswith("{") else json.load(open(sys.argv[4])))
rng = np.random.default_rng(P["seed"])
sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-9)

z = dict(np.load(WORK + "/" + IN + ".npz")); v = z["v"].astype("f8"); f = z["f"]
t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]) if (f[:, 3] >= 0).any() else f[:, :3]
fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); area = np.linalg.norm(fn, axis=1) / 2
# a taller skull is groomed squeezed to the common crown height, then stretched back: same style on every head
CROWN = 0.103; ky = v[:, 1].max() / CROWN; ky = ky if ky > 1.1 else 1.0
v[:, 1] = np.where(v[:, 1] > 0, v[:, 1] / ky, v[:, 1])
vn = np.zeros_like(v)
for k in range(3): np.add.at(vn, t[:, k], fn)
vn = unit(vn); tree = cKDTree(v)


def hairline(p):
    phi = np.degrees(np.arctan2(np.abs(p[:, 0]), p[:, 2] + 0.07))
    return np.interp(phi, [0, 18, 32, 44, 54, 62, 70, 80, 105, 118, 135, 180], [0.072, 0.071, 0.064, 0.050, 0.030, 0.006, 0.010, 0.027, 0.022, -0.03, -0.062, -0.0635]), phi


c = v[t].mean(1); hl, _ = hairline(c)
ear = (np.abs(c[:, 0]) > 0.071) & (c[:, 1] < 0.03) & (c[:, 2] > -0.085)
w = area * sm(-0.001, 0.007, c[:, 1] - hl) * ~ear * (c[:, 1] > -0.075)
tri = rng.choice(len(t), P["n"], p=w / w.sum()); a, b = rng.uniform(size=(2, P["n"])); m = a + b > 1; a[m], b[m] = 1 - a[m], 1 - b[m]
root = v[t[tri, 0]] * (1 - a - b)[:, None] + v[t[tri, 1]] * a[:, None] + v[t[tri, 2]] * b[:, None]; n0 = unit(fn[tri])
hl, phi = hairline(root); N = len(root)

# large locks share direction, length and lift
bigc = root[rng.choice(N, P["big"], replace=False)]; big = cKDTree(bigc * [1, 1, 1.0]).query(root)[1]
jit = rng.normal(size=(P["big"], 4))
part = root[:, 0] - (P["part_x"] + 0.004 * np.sin(root[:, 2] * 90) + rng.normal(0, 0.0045, N)); side = np.where(part > 0, 1.0, -1.0)
crown = v[:, 1].max(); whorl = np.array([P["part_x"], crown, -0.115])
top = sm(0.03, 0.085, root[:, 1])
away = unit(root - whorl); away[:, 1] = 0; away = unit(away)
lat = np.stack([side, np.zeros(N), np.full(N, -0.25)], 1)
fr = sm(-0.150, -0.055, root[:, 2])[:, None]
d = unit(lat * fr + away * (1 - fr) + np.array([0, -0.9, 0]) * (1 - top)[:, None])
# see-through bangs: a thin share of the front roots falls forward
isb = (root[:, 1] - hl < 0.026) & (np.abs(root[:, 0]) < 0.040) & (root[:, 2] > -0.055)
lockb = rng.uniform(size=P["big"]); bang = isb & (rng.uniform(size=N) < 0.62)
sweep = np.where(root[:, 0] > P["part_x"], 1, -1) * (0.10 + 0.28 * sm(0.0, 0.04, np.abs(root[:, 0]))) + 0.10 * jit[big, 0]
frontal = isb & ~bang; d[frontal] = unit(np.stack([side * 0.8, np.full(N, 0.35), np.full(N, -0.75)], 1))[frontal]  # combed back, not across the forehead
d[bang] = unit(np.stack([sweep, np.full(N, 0.10), np.full(N, 1.0)], 1))[bang]
depth = rng.beta(1.6, 1.2, N)
lift = (0.0022 + 0.0135 * depth * P["volume"] * (0.45 + 0.55 * top)) * (1 + 0.13 * jit[big, 1])
end = P["end_y"] + 0.012 * jit[big, 2] * 0.6 + rng.normal(0, 0.005, N) + 0.034 * depth * top - 0.014 * sm(100, 170, phi)
end = np.where(bang, P["bang_end"] + 0.006 * jit[big, 2] + rng.normal(0, 0.004, N) - 0.012 * sm(0.012, 0.045, np.abs(root[:, 0])), end)

K, step = 62, 0.0048
pts = np.zeros((N, K, 3)); pts[:, 0] = root - n0 * 0.0006; vel = unit(d + n0 * 0.35); alive = np.ones(N, bool); ln = np.zeros(N)
for k in range(1, K):
    p = pts[:, k - 1]; q = p + vel * step
    g = np.where(bang, 0.17, 0.125 + 0.05 * (1 - top)); vel = unit(vel * (1 - g)[:, None] + np.array([0, -1.0, 0]) * g[:, None])
    low = sm(-0.045, -0.095, q[:, 1]) * ~bang; vel[:, 0] -= 0.055 * low * np.sign(q[:, 0]) * (np.abs(q[:, 0]) > 0.05); vel[:, 2] += 0.03 * low * (q[:, 2] < -0.09)
    dist, i = tree.query(q, workers=4); nn = vn[i]; s = ((q - v[i]) * nn).sum(1); want = lift * np.where(top > 0.5, sm(0, 0.075, k * step), sm(0, 0.030, k * step)) * np.where(bang, 0.55, 1.0)
    inside = (s < want) & (dist < 0.05); push = np.where(inside, want - s, 0.0) * 0.55
    far = (s > want + 0.003) & (dist < 0.08) & ~bang; pull = np.where(far, np.minimum((s - want - 0.003) * 0.35, 0.0016), 0) * (1 - 0.6 * sm(-0.04, -0.09, q[:, 1])) * sm(0.100, 0.010, q[:, 1])
    q = q - nn * pull[:, None]
    q = q + nn * push[:, None]; vn_in = np.minimum((vel * nn).sum(1), 0) * inside; vel = unit(vel - nn * vn_in[:, None])
    # keep side hair off the face
    face = ~bang & (q[:, 2] > -0.035) & (q[:, 1] < 0.062) & (np.abs(q[:, 0]) < 0.0635); q[face, 0] += (np.sign(root[face, 0]) * 0.0635 - q[face, 0]) * 0.35; q[face, 2] -= 0.0012
    stop = alive & (q[:, 1] < end); q = np.where((alive & ~stop)[:, None], q, p); pts[:, k] = q; ln += np.where(alive & ~stop, step, 0); alive &= ~stop
# resample by arc length
M = 26; seg = np.linalg.norm(np.diff(pts, axis=1), axis=2); cum = np.c_[np.zeros(N), np.cumsum(seg, 1)]; ok = cum[:, -1] > 0.015
pts, cum, root, big, bang, depth = pts[ok], cum[ok], root[ok], big[ok], bang[ok], depth[ok]; N = len(pts); u = np.linspace(0, 1, M)
flat = cum / cum[:, -1:] + np.arange(cum.shape[1]) * 1e-9; out = np.empty((N, M, 3))
for ax in range(3):
    ofs = np.arange(N)[:, None] * 2.0; out[:, :, ax] = np.interp((u + ofs).ravel(), (flat + ofs).ravel(), pts[:, :, ax].ravel()).reshape(N, M)


def gather(x, centers, strength, power, twist=0.0):
    """Pulls each strand to its lock's guide strand, more towards the tip."""
    key = np.concatenate([x[:, 0], x[:, M // 2] * 0.8, x[:, -1] * 0.5, 0.2 * bang[:, None]], 1); gi = rng.choice(N, centers, replace=False); own = cKDTree(key[gi]).query(key)[1]
    guide = x[gi][own]; k = (strength * u ** power)[None, :, None] * rng.uniform(0.65, 1.0, (N, 1, 1)); return x * (1 - k) + guide * k, own


out, o1 = gather(out, P["big"], 0.50, 1.6)
wob = rng.normal(size=(P["big"], 3)); ph = rng.uniform(0, 6.28, P["big"])
out += (np.sin(u[None, :, None] * 5.0 + ph[o1][:, None, None]) * wob[o1][:, None, :] * 0.0021) * (u ** 1.3)[None, :, None]
out, o2 = gather(out, P["small"], 0.72, 1.1)
wob = rng.normal(size=(P["small"], 3)); ph = rng.uniform(0, 6.28, P["small"])
out += (np.sin(u[None, :, None] * 7.0 + ph[o2][:, None, None]) * wob[o2][:, None, :] * 0.0011) * (u ** 1.1)[None, :, None]
fly = rng.uniform(size=N) < P["fly"]
nz = np.cumsum(rng.normal(0, 0.0007, (N, M, 3)), 1) * u[None, :, None]; out += nz * np.where(fly, 2.3, 0.33)[:, None, None]
dirn = unit(out[:, M // 2] - [0, 0.0, -0.07]); out += np.where(fly, rng.uniform(0.0, 0.009, N), 0)[:, None, None] * dirn[:, None] * (u ** 1.4)[None, :, None]
# never under the skin
dist, i = tree.query(out[:, 1:].reshape(-1, 3)); s = ((out[:, 1:].reshape(-1, 3) - v[i]) * vn[i]).sum(1); push = np.clip(0.0007 - s, 0, 0.02) * (dist < 0.03)
out[:, 1:] += (vn[i] * push[:, None]).reshape(N, M - 1, 3)
out[..., 1] = np.where(out[..., 1] > 0, out[..., 1] * ky, out[..., 1])
r = (4.6e-5 * rng.uniform(0.75, 1.15, N))[:, None] * (1 - 0.75 * sm(0.72, 1.0, u))[None]
z["groom"] = out.astype("f4"); z["groom_r"] = r.astype("f4")
# scalp tint under the hair
hv, _ = hairline(v); z["a_scalp"] = (sm(-0.002, 0.010, v[:, 1] - hv) * ~((np.abs(v[:, 0]) > 0.071) & (v[:, 1] < 0.03) & (v[:, 2] > -0.085)) * (v[:, 1] > -0.08)).astype("f4")
np.savez(WORK + "/" + OUT + ".npz", **z)
print(OUT, N, "strands, bangs", int(bang.sum()), "length mm", np.round(np.percentile(cum[:, -1], [5, 50, 95]) * 1000))
