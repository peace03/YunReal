"""Second bob: finer, denser roots, three lock levels that taper and separate, see-through bangs made of single wisps,
baby hairs along the hairline. Same physics as groom.py. python -I groom2.py <work> <in> <out> [params.json or {..}]"""
import json, sys
import numpy as np
from scipy.spatial import cKDTree

WORK, IN, OUT = sys.argv[1:4]
P = {"n": 84000, "part_x": 0.012, "end_y": -0.098, "seed": 11, "big": 230, "mid": 1100, "small": 6500, "fly": 0.05, "bang_end": 0.021, "volume": 1.0}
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
bang = np.zeros(N, bool)  # the fringe is built below, wisp by wisp
sweep = np.where(root[:, 0] > P["part_x"], 1, -1) * (0.10 + 0.28 * sm(0.0, 0.04, np.abs(root[:, 0]))) + 0.10 * jit[big, 0]
frontal = isb & ~bang; d[frontal] = unit(np.stack([side * 0.8, np.full(N, 0.35), np.full(N, -0.75)], 1))[frontal]  # combed back, not across the forehead
d[bang] = unit(np.stack([sweep, np.full(N, 0.10), np.full(N, 1.0)], 1))[bang]
depth = rng.beta(1.6, 1.2, N)
lift = (0.0022 + 0.0150 * depth * P["volume"] * (0.45 + 0.55 * top)) * (1 + 0.30 * np.clip(jit[big, 1], -1.6, 1.6))
end = P["end_y"] + 0.0085 * jit[big, 2] + rng.normal(0, 0.005, N) + 0.034 * depth * top - 0.014 * sm(100, 170, phi)
end = np.where(bang, P["bang_end"] + 0.006 * jit[big, 2] + rng.normal(0, 0.004, N) - 0.012 * sm(0.012, 0.045, np.abs(root[:, 0])), end)

side_x = 0.0640 + 0.0022 * np.clip(jit[big, 3], -1.5, 1.5)
K, step = 62, 0.0048
pts = np.zeros((N, K, 3)); pts[:, 0] = root - n0 * 0.0006; vel = unit(d + n0 * 0.35); alive = np.ones(N, bool); ln = np.zeros(N)
for k in range(1, K):
    p = pts[:, k - 1]; q = p + vel * step
    g = np.where(bang, 0.17, 0.125 + 0.05 * (1 - top)); vel = unit(vel * (1 - g)[:, None] + np.array([0, -1.0, 0]) * g[:, None])
    low = sm(-0.045, -0.095, q[:, 1]) * ~bang; vel[:, 0] -= (0.055 + 0.05 * jit[big, 3]) * low * np.sign(q[:, 0]) * (np.abs(q[:, 0]) > 0.05); vel[:, 2] += 0.03 * low * (q[:, 2] < -0.09)
    dist, i = tree.query(q, workers=4); nn = vn[i]; s = ((q - v[i]) * nn).sum(1); want = lift * np.where(top > 0.5, sm(0, 0.075, k * step), sm(0, 0.030, k * step)) * np.where(bang, 0.55, 1.0)
    inside = (s < want) & (dist < 0.05); push = np.where(inside, want - s, 0.0) * 0.55
    far = (s > want + 0.003) & (dist < 0.08) & ~bang; pull = np.where(far, np.minimum((s - want - 0.003) * 0.35, 0.0016), 0) * (1 - 0.6 * sm(-0.04, -0.09, q[:, 1])) * sm(0.100, 0.010, q[:, 1])
    q = q - nn * pull[:, None]
    q = q + nn * push[:, None]; vn_in = np.minimum((vel * nn).sum(1), 0) * inside; vel = unit(vel - nn * vn_in[:, None])
    # keep side hair off the face
    face = ~bang & (q[:, 2] > -0.035) & (q[:, 1] < 0.062) & (np.abs(q[:, 0]) < side_x); q[face, 0] += (np.sign(root[face, 0]) * side_x[face] - q[face, 0]) * 0.35; q[face, 2] -= 0.0012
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


def level(x, n, strength, power, wave, freq):
    x, own = gather(x, n, 1.0, power) if strength is None else gather(x, n, strength, power)
    w, ph = rng.normal(size=(n, 3)), rng.uniform(0, 6.28, (n, 3))
    return x + np.sin(u[None, :, None] * freq + ph[own][:, None]) * w[own][:, None] * wave * (u ** 1.2)[None, :, None]


out = level(out, P["big"], 0.42, 1.8, 0.0030, 4.0)
out = level(out, P["mid"], 0.62, 1.5, 0.0016, 6.0)
out = level(out, P["small"], 0.80, 1.0, 0.0008, 8.0)
fly = rng.uniform(size=N) < P["fly"]
nz = np.cumsum(rng.normal(0, 0.0007, (N, M, 3)), 1) * u[None, :, None]; out += nz * np.where(fly, 2.3, 0.33)[:, None, None]
dirn = unit(out[:, M // 2] - [0, 0.0, -0.07]); out += np.where(fly, rng.uniform(0.0, 0.009, N), 0)[:, None, None] * dirn[:, None] * (u ** 1.4)[None, :, None]
# ---- fringe: single wisps with air between them, then stray and baby hairs
front = np.where((v[:, 2] > -0.06) & (vn[:, 2] > -0.2))[0]; ft = cKDTree(v[front][:, :2])


def skin_at(xy): i = front[ft.query(xy)[1]]; return v[i], vn[i]


def fall(x0, up, x1, y1, off):
    """Bezier from a root above the hairline, over the brow bone, to a tip hanging `off` in front of the skin."""
    r0, n0 = skin_at(np.c_[x0, hairline(np.c_[x0, 0 * x0, np.full(len(x0), 0.005)])[0] + up]); tip, _ = skin_at(np.c_[x1, y1]); tip = np.c_[x1, y1, tip[:, 2] + off]
    a = r0 + n0 * 0.010 + np.c_[(x1 - x0) * 0.15, np.full(len(x0), 0.004), np.full(len(x0), 0.007)]; c = tip + np.c_[(x0 - x1) * 0.25, (r0[:, 1] - y1) * 0.45, 0.0035 + 0 * x0]; t = u[None, :, None]
    return ((1 - t) ** 3 * r0[:, None] + 3 * (1 - t) ** 2 * t * a[:, None] + 3 * (1 - t) * t ** 2 * c[:, None] + t ** 3 * tip[:, None])


# x root, x tip, y tip, strands, sideways bow (mm); neighbours differ in width, length and lean, leaning away from the parting
W = P.get("wisps", [[-34, -48, 2, 190, -6], [-27, -39, 11, 130, -5], [-21, -28, 23, 45, -3], [-15, -24, 14, 170, -5], [-9, -12, 27, 55, -2], [-3, -8, 16, 120, -4], [4, 3, 29, 45, 1], [11, 18, 19, 120, 4], [18, 29, 13, 180, 5], [23, 33, 25, 45, 3], [29, 42, 9, 150, 6], [35, 50, 0, 190, 6]])
fr_, rad = [], []
for x0, x1, y1, cnt, bow in W:
    k = rng.normal(size=(cnt, 4)); q = rng.uniform(0, 1, cnt); wide = 0.45 + cnt / 210
    nsub = max(2, cnt // 26); mid = np.sort(rng.normal(0, 1, nsub)); own = rng.integers(0, nsub, cnt); k[:, 0] = mid[own] + 0.13 * k[:, 0]  # thin sub-locks: dark cores, bare skin between them
    # a strand keeps its place across the wisp from root to tip, so strands run side by side instead of crossing
    p = fall(x0 * 1e-3 + 0.0030 * wide * k[:, 0], 0.003 + 0.017 * q, x1 * 1e-3 + 0.0013 * wide * k[:, 0] + 0.00012 * k[:, 1], y1 * 1e-3 + 0.0030 * rng.normal(size=nsub)[own] + 0.0055 * rng.exponential(1.0, cnt).clip(0, 3), 0.0050 + 0.0012 * rng.normal() + 0.0004 * k[:, 3])
    p[:, :, 0] += (bow * 1e-3 * np.sin(np.pi * u) + 0.0010 * np.sin(u * rng.uniform(3, 5) + rng.uniform(0, 6)) * u)[None]; fr_.append(p); rad.append(np.full(cnt, 4.0e-5))
    m = max(4, cnt // 9); p = fall(x0 * 1e-3 + rng.normal(0, 0.004, m), rng.uniform(0.003, 0.02, m), x1 * 1e-3 + rng.normal(0, 0.0045, m), y1 * 1e-3 + rng.uniform(-0.002, 0.012, m), rng.uniform(0.003, 0.008, m)); p[:, :, 0] += bow * 1e-3 * np.sin(np.pi * u)[None]; fr_.append(p); rad.append(np.full(m, 2.8e-5))
m = P.get("strays", 26); x0 = rng.uniform(-0.038, 0.038, m); fr_.append(fall(x0, rng.uniform(0.002, 0.016, m), x0 * 1.15 + rng.normal(0, 0.006, m), rng.uniform(0.010, 0.045, m), rng.uniform(0.002, 0.008, m))); rad.append(np.full(m, 2.7e-5))
cand = np.where((np.abs(v[:, 1] - hairline(v)[0]) < 0.004) & (v[:, 2] > -0.085) & (np.abs(v[:, 0]) < 0.0705))[0]; m = P.get("baby", 1500); i = rng.choice(cand, m); g = vn[i]
dirb = np.stack([np.sign(v[i, 0]) * 0.55, 0.45 - 0.9 * sm(0.03, 0.055, np.abs(v[i, 0])), np.full(m, -0.5)], 1) + rng.normal(0, 0.35, (m, 3)); dirb = unit(dirb - g * (dirb * g).sum(1)[:, None]); lb = rng.uniform(0.005, 0.017, m)[:, None, None]; t = u[None, :, None]
fr_.append(v[i][:, None] + rng.normal(0, 0.0012, (m, 1, 3)) + (dirb[:, None] * t + g[:, None] * (0.45 * t - 0.4 * t * t) + np.array([0, -0.25, 0]) * t * t) * lb); rad.append(np.full(m, 2.1e-5))
on_face = ((out[..., 2] > -0.040) & (np.abs(out[..., 0]) < 0.0605) & (out[..., 1] < hairline(out.reshape(-1, 3))[0].reshape(out.shape[:2]) - 0.004) & (out[..., 1] > -0.115)).any(1); out = out[~on_face]  # loose hairs of the sides do not cross the face
fringe = np.concatenate(fr_); out = np.concatenate([out, fringe]); N = len(out); main = N - len(fringe)
# never under the skin
dist, i = tree.query(out[:, 1:].reshape(-1, 3)); s = ((out[:, 1:].reshape(-1, 3) - v[i]) * vn[i]).sum(1); push = np.clip(0.0007 - s, 0, 0.02) * (dist < 0.03)
out[:, 1:] += (vn[i] * push[:, None]).reshape(N, M - 1, 3)
out[..., 1] = np.where(out[..., 1] > 0, out[..., 1] * ky, out[..., 1])
r = (np.r_[np.full(main, 3.8e-5), np.concatenate(rad)] * rng.uniform(0.75, 1.15, N))[:, None] * (1 - 0.75 * sm(0.72, 1.0, u))[None]
z["groom"] = out.astype("f4"); z["groom_r"] = r.astype("f4")
# scalp tint under the hair
hv, _ = hairline(v); z["a_scalp"] = (sm(-0.002, 0.010, v[:, 1] - hv) * ~((np.abs(v[:, 0]) > 0.071) & (v[:, 1] < 0.03) & (v[:, 2] > -0.085)) * (v[:, 1] > -0.08)).astype("f4")
np.savez(WORK + "/" + OUT + ".npz", **z)
print(OUT, N, "strands, fringe", len(fringe), "dropped", int(on_face.sum()), "length mm", np.round(np.percentile(cum[:, -1], [5, 50, 95]) * 1000))
