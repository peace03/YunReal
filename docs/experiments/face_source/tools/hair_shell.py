"""The sculpted hair volume AnyHair grows strands from: closed, tapering locks laid over the head, parted off centre, a layered
bob with lift at the roots and soft side-swept front pieces. Own shape, no downloaded hair mesh.
python -I hair_shell.py <work> <in> <out> [params json]   -> <work>/<out>.npz (v, f triangles, part = lock id; metres, Y up, +Z front)"""
import json, sys
import numpy as np
from scipy.spatial import cKDTree

WORK, IN, OUT = sys.argv[1:4]
P = {"seed": 21, "locks": 300, "part_x": 0.010, "loft": 0.019, "end": -0.112, "curl": 0.020, "width": 0.0125, "thick": 0.0042, "open": 51, "rise": 0.45, "ridge": 0.45, "bangs": "curtain", "tip": 0.16, "front_cut": 0.040, "ear_mm": 0, "end_sd": 0.0045, "side": 0, "front_w": 1.0}
if len(sys.argv) > 4: P.update(json.loads(sys.argv[4]))
rng = np.random.default_rng(P["seed"])
sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-9)
z = np.load(WORK + "/" + IN + ".npz"); v = z["v"].astype("f8"); f = z["f"]
C = np.array([0, 0.015, -0.075])  # middle of the skull
ear = (np.abs(v[:, 0]) > 0.0715) & (v[:, 1] < 0.03) & (v[:, 2] > -0.10) & (v[:, 2] < -0.02)
ok = ~ear & (v[:, 1] > -0.03) & ~(z["a_inner"] > 0.1); D = unit(v[ok] - C); RD = np.linalg.norm(v[ok] - C, axis=1); dt = cKDTree(D)


def skull(d):
    dd, i = dt.query(d, k=24); return (RD[i] * np.exp(-(dd / 0.10) ** 2)).sum(-1) / np.exp(-(dd / 0.10) ** 2).sum(-1)


def hairline(p):
    phi = np.degrees(np.arctan2(np.abs(p[:, 0]), p[:, 2] + 0.07))
    return np.interp(phi, [0, 18, 32, 44, 54, 62, 70, 80, 105, 118, 135, 180], [0.066, 0.065, 0.059, 0.046, 0.028, 0.006, 0.010, 0.027, 0.022, -0.03, -0.062, -0.0635]), phi


# column under the widest part of the head, one radius per azimuth
az = lambda a: np.stack([np.sin(a), np.zeros_like(a), np.cos(a)], -1)
grid = np.linspace(-np.pi, np.pi, 181); colr = np.max([skull(unit(az(grid) + [0, h, 0])) * np.linalg.norm(np.stack([np.sin(grid), 0 * grid, np.cos(grid)], -1), axis=1) / np.sqrt(1 + h * h) for h in (-0.05, 0.1, 0.25)], 0)
if P["ear_mm"]:  # hang outside the ear instead of behind it
    ev = v[ear & (v[:, 1] < 0.02) & (v[:, 1] > -0.075)]; ea = np.arctan2(ev[:, 0], ev[:, 2] - C[2]); er = np.hypot(ev[:, 0], ev[:, 2] - C[2]); need = np.array([er[np.abs(ea - g) < 0.12].max(initial=0) for g in grid]) + P["ear_mm"] * 1e-3
    need = np.where(need > 0.03, need, 0); colr = np.maximum(colr, need); k = np.exp(-(np.arange(-12, 13) / 5.0) ** 2); colr = np.maximum(colr, np.convolve(np.r_[colr[-13:-1], colr, colr[1:13]], k / k.sum(), "valid"))
colr += 0.009 * np.exp(-((np.abs(grid) - 1.75) / 0.35) ** 2)  # room for the ear
col = lambda a: np.interp((a + np.pi) % (2 * np.pi) - np.pi, grid, colr)
# roots spread evenly over the scalp
tri = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); c = v[tri].mean(1); hl, phi = hairline(c); area = np.linalg.norm(np.cross(v[tri[:, 1]] - v[tri[:, 0]], v[tri[:, 2]] - v[tri[:, 0]]), axis=1)
w = area * (c[:, 1] > hl + 0.002) * ~((np.abs(c[:, 0]) > 0.0705) & (c[:, 1] < 0.03) & (c[:, 2] > -0.09)); cand = c[rng.choice(len(c), 12000, p=w / w.sum())]
pick = [0]; d = np.full(len(cand), 9.0)
for _ in range(P["locks"] - 1): d = np.minimum(d, np.linalg.norm(cand - cand[pick[-1]], axis=1)); pick.append(int(d.argmax()))
root = cand[pick]
if P["side"]: m = cand[(np.abs(cand[:, 0]) > 0.040) & (cand[:, 2] > -0.085) & (cand[:, 2] < 0.0) & (cand[:, 1] > 0.02)]; root = np.r_[root, m[rng.choice(len(m), P["side"], replace=False)]]  # a second layer in front of the ear
pz = np.linspace(0.005, -0.112, 40); pd = unit(np.stack([np.full(40, P["part_x"]) + 0.002 * np.sin(pz * 60), np.full(40, 0.09), pz - C[2]], 1))  # parting line, as directions
U, K = np.linspace(0, 1, 34), 34; locks = []


def ribbon(path, wide, thick, tip, wob=0.0, roll=0.0):
    t = np.gradient(path, axis=0); t = unit(t); o = path - (C + [0, 0, 0]); o[:, 1] = np.where(path[:, 1] < C[1], 0, o[:, 1]); o = unit(o); n = unit(o - t * (o * t).sum(1)[:, None]); b = np.cross(t, n)
    b, n = b * np.cos(roll) + n * np.sin(roll), n * np.cos(roll) - b * np.sin(roll)
    s = np.linspace(0, 1, len(path)); ww = wide * (0.62 + 0.38 * sm(0, 0.35, s)) * (1 - (1 - tip) * sm(0.55, 1.0, s) ** 1.3); tt = thick * (0.55 + 0.45 * sm(0, 0.3, s)) * (1 - 0.8 * sm(0.6, 1.0, s))
    a = np.linspace(0, 2 * np.pi, 12, endpoint=False); x, y = np.cos(a), np.sin(a) * (1 - 0.35 * np.cos(a) ** 2); y = np.where(y < 0, y * 0.6, y)
    r = path[:, None] + b[:, None] * (x[None, :, None] * ww[:, None, None] / 2) + n[:, None] * (y[None, :, None] * tt[:, None, None] / 2)
    m, k = len(path), len(a); q = np.array([[i * k + j, i * k + (j + 1) % k, (i + 1) * k + (j + 1) % k, (i + 1) * k + j] for i in range(m - 1) for j in range(k)])
    vv = np.r_[r.reshape(-1, 3), path[:1], path[-1:]]; e = m * k
    ff = np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]], [[(j + 1) % k, j, e] for j in range(k)], [[(m - 1) * k + j, (m - 1) * k + (j + 1) % k, e + 1] for j in range(k)]])
    c = vv[ff]; vol = np.einsum("ij,ij->i", c[:, 0], np.cross(c[:, 1], c[:, 2])).sum(); locks.append((vv, ff if vol > 0 else ff[:, ::-1]))


def resample(p, k=K):
    s = np.r_[0, np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))]; return np.stack([np.interp(np.linspace(0, s[-1], k), s, p[:, i]) for i in range(3)], 1)


def smooth(p, n=3):
    for _ in range(n): p[1:-1] = 0.25 * p[:-2] + 0.5 * p[1:-1] + 0.25 * p[2:]
    return p


for i, r0 in enumerate(root):
    u0 = unit(r0 - C); j = np.argmax(pd @ u0); p = pd[j]; g = u0 - p * (u0 @ p); near = np.linalg.norm(g)
    side = np.sign(r0[0] - P["part_x"] - 0.002 * np.sin(r0[2] * 60)); lat = np.array([side, 0, -0.10]); g = unit(g) if near > 0.05 else unit(lat)
    if 0 < j < 39: g = unit(g * 0.55 + unit(lat - p * (lat @ p)) * 0.45)
    # great circle away from the parting, down to the widest part of the head
    h = unit(g - u0 * (g @ u0)); ang = np.arctan2(u0[1], -h[1]) if h[1] < -1e-3 else np.pi / 2
    ue = u0 * np.cos(ang) + h * np.sin(ang); a = np.arctan2(ue[0], ue[2]); lim = np.radians(P["open"] + rng.uniform(-3, 7))
    if abs(a) < lim: a = lim * (side if abs(a) < 0.6 else np.sign(a))
    a += rng.normal(0, 0.045); depth = rng.uniform(0, 1) ** 0.8; topness = sm(0.02, 0.09, r0[1])
    if r0[1] < 0.012: depth *= 0.35
    ph = np.degrees(abs(a)); frontal = sm(100, 58, ph)
    end = P["end"] + 0.034 * depth * topness - 0.006 * sm(110, 165, ph) + frontal * rng.uniform(0.0, P["front_cut"]) + rng.normal(0, P["end_sd"])
    lift = (0.0035 + P["loft"] * (0.30 + 0.70 * topness) * (P["ridge"] + (1 - P["ridge"]) * depth)) * rng.uniform(0.85, 1.15)
    ue = az(np.array([a]))[0]; om = np.arccos(np.clip(u0 @ ue, -1, 1)); t = np.linspace(0, 1, 26)[:, None]; dirs = (np.sin((1 - t) * om) * u0 + np.sin(t * om) * ue) / np.sin(om)
    dome = C + dirs * (skull(dirs) + 0.0005 + lift * (0.42 + 0.58 * sm(0, P["rise"], t[:, 0])))[:, None]
    R = np.linalg.norm(dome[-1] - C); Rc = max(col(a), skull(ue[None])[0]) + lift * 0.9; y = np.linspace(C[1], end, 24)[1:]; q = (C[1] - y) / (C[1] - end)
    drop = C[1] - y; rr = R + (Rc - R) * sm(0, 0.03, drop) - P["curl"] * (0.6 + 0.7 * sm(120, 165, ph)) * sm(0.045, 0.135, drop) ** 1.2 - 0.004 * frontal * q
    aa = a + 0.10 * rng.normal() * q ** 2 - np.sign(a) * 0.10 * frontal * np.sin(np.pi * q) * 0.5 + np.sign(a) * 0.05 * frontal * q
    fall = C + az(aa) * rr[:, None]; fall[:, 1] = y; path = smooth(resample(np.r_[dome, fall]), 4)
    wv = rng.normal(0, 1, (2, 3)); s = U[:, None]; path = path + (np.sin(s * 5 + wv[0]) * wv[1]) * 0.0011 * s
    path[:3] += ((r0 + u0 * 0.0030) - path[0]) * np.array([1.0, 0.6, 0.25])[:, None]
    ribbon(path, P["width"] * (P["front_w"] if r0[2] > -0.005 and r0[1] > 0.05 else 1.0) * rng.uniform(0.75, 1.3), P["thick"] * rng.uniform(0.8, 1.25), P["tip"], roll=rng.normal(0, 0.16))

# front pieces: rise from the parting, turn over and sweep out beside the eyes; a few thin ones cross the forehead
front = np.where((v[:, 2] > -0.06) & ~(z["a_inner"] > 0.1))[0]; ft = cKDTree(v[front][:, :2]); skin = lambda x, y: v[front[ft.query([x, y])[1]]]
bez = lambda pts: np.stack([sum(co * p for co, p in zip(((1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3), pts)) for t in np.linspace(0, 1, K)])
# x root, how far behind the hairline, x tip, y tip, distance from the skin, width (mm)
px = P["part_x"] * 1e3
if P["bangs"] == "airy":  # light fringe that ends at the brows, thinner in the middle, longer at the sides
    F = [[px + a, 5 + 9 * rng.uniform(), px * 0.6 + 1.25 * a + (4 if a > 0 else -4), 9 + 9 * rng.uniform() - 0.010 * a * a, 6, 8.5 + 3 * rng.uniform()] for a in (-33, -28, -23, -18, -13, -8, -3, 3, 8, 13, 18, 23, 28, 33)]
    F += [[px - 30, 10, -63, -38, 9, 11], [px - 36, 7, -65, -58, 10, 11], [px + 26, 10, 63, -36, 9, 11], [px + 32, 7, 65, -60, 10, 11]]
else:  # curtain: rises from the parting, turns over and leaves the forehead open
    F = []
    for s in (-1, 1): F += [[px + s * a, b, s * c, d + P.get("front_y", 0), e, g] for a, b, c, d, e, g in ((2, 13, 62, -30, 9, 12), (4, 7, 57, -14, 8, 10), (8, 17, 65, -52, 11, 13), (13, 9, 63, -40, 10, 12), (19, 13, 66, -64, 11, 13), (24, 7, 64, -54, 9, 11), (6, 5, 51, -1, 7, 7))]
F = P.get("front") or F
for x0, back, x1, y1, off, wd in F:
    x0 = np.array([x0, back, x1, y1, off, wd]) * 1e-3 + rng.normal(0, 1, 6) * [0.0012, 0.0012, 0.0015, 0.003, 0.0008, 0.0004]; x0, back, x1, y1, off, wd = x0
    y0 = hairline(np.array([[x0, 0, 0.005]]))[0][0] + back; r0 = skin(x0, y0); n0 = unit(r0 - C); tip = skin(np.clip(x1, -0.058, 0.058), y1); e = np.array([x1, y1, tip[2] + off]); s = np.sign(x1)
    a = r0 + n0 * 0.017 + [s * 0.006, 0.006, 0.010]; m = np.array([x0 + (x1 - x0) * 0.88 + s * 0.006, y0 * 0.62 + y1 * 0.38, skin(np.clip(x0 + (x1 - x0) * 0.8, -0.055, 0.055), max(y0 * 0.55 + y1 * 0.45, 0.0))[2] + off + 0.006])
    p = bez([r0 - n0 * 0.001, a, m, e]); p[:, 0] -= s * 0.004 * sm(0.7, 1.0, U) ** 2; ribbon(resample(p), wd, wd * 0.30, 0.12, roll=rng.normal(0, 0.12))

o = np.cumsum([0] + [len(a) for a, _ in locks]); V = np.concatenate([a for a, _ in locks]); T = np.concatenate([b + k for (_, b), k in zip(locks, o)])
np.savez(WORK + "/" + OUT + ".npz", v=V.astype("f4"), f=np.c_[T, np.full(len(T), -1)].astype("i4"), part=np.repeat(np.arange(len(locks)), [len(b) for _, b in locks]))
print(OUT, len(locks), "locks", len(V), "verts", len(T), "triangles")
