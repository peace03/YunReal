"""Second look for a sculpted head: heals the skin under the ear lobe, breaks the symmetry a little, paints zone masks
(blood, sallow, shine, pores, fine lines, wet lid edge) and grows peach fuzz. The first look stays reproducible with sculpt.py alone.
python -I look2.py <work> <in> <out> [params json]"""
import json, sys
import numpy as np
from scipy import sparse
from scipy.spatial import cKDTree

WORK, IN, OUT = sys.argv[1:4]
P = {"seed": 5, "fuzz": 30000, "asym_mm": 0.55, "lobe_its": 500, "wing_mm": 0.0}
if len(sys.argv) > 4: P.update(json.loads(sys.argv[4]) if sys.argv[4].startswith("{") else json.load(open(sys.argv[4])))
rng = np.random.default_rng(P["seed"])
sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
G = lambda x, s: np.exp(-0.5 * (x / s) ** 2)
unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-9)
z = dict(np.load(WORK + "/" + IN + ".npz")); v = z["v"].astype("f8"); f = z["f"]; L = z["lm"]; N = len(v)
quad = f[f[:, 3] >= 0]; tris = np.concatenate([f[:, :3], quad[:, [0, 2, 3]]])


def normals(v):
    fn = np.cross(v[tris[:, 1]] - v[tris[:, 0]], v[tris[:, 2]] - v[tris[:, 0]]); n = np.zeros_like(v)
    for k in range(3): np.add.at(n, tris[:, k], fn)
    return unit(n), np.linalg.norm(fn, axis=1) / 2


e = np.concatenate([quad[:, [0, 1]], quad[:, [1, 2]], quad[:, [2, 3]], quad[:, [3, 0]]])
A = sparse.csr_matrix((np.ones(2 * len(e)), (np.r_[e[:, 0], e[:, 1]], np.r_[e[:, 1], e[:, 0]])), (N, N)); A.data[:] = 1
avg = sparse.diags(1 / np.maximum(np.asarray(A.sum(1)).ravel(), 1)) @ A


def heal(v, w, its):
    """Diffuses the surface inside the mask; the rim of the mask holds it."""
    ids = np.where(w > 1e-3)[0]; M = avg[ids]; ww = w[ids][:, None]; v = v.copy()
    for _ in range(its): v[ids] += ww * (M @ v - v[ids])
    return v


def full(v, w, its):
    """heal without the loss of volume: only bumps go, the wide part of the change is put back."""
    h = heal(v, w, its); s = P.get("keep_mm")
    if not s: return h
    s *= 1e-3; ids = np.where(np.linalg.norm(v - h, axis=1) > 1e-7)[0]; near = np.where(cKDTree(v[ids][::4]).query(v, distance_upper_bound=2.5 * s)[0] < 9)[0]; k = near[::3]; T = cKDTree(h[k]); dl = (v - h)[k]; o = h.copy()
    for a in range(0, len(near), 4000):
        q = near[a:a + 4000]; dd, i = T.query(h[q], k=400, distance_upper_bound=3 * s, workers=-1); g = np.where(np.isfinite(dd), np.exp(-0.5 * (np.minimum(dd, 1) / s) ** 2), 0); o[q] += (dl[np.minimum(i, len(k) - 1)] * g[..., None]).sum(1) / np.maximum(g.sum(1), 1e-9)[:, None]
    return o


ax, y, d = np.abs(v[:, 0]), v[:, 1], v[:, 2]
lobe = np.array([P.get("lobe_y", -0.079), P.get("lobe_z", -0.064)])
r = np.hypot((y - lobe[0]) / P.get("lobe_ry", 0.026), (d - lobe[1]) / P.get("lobe_rz", 0.030)); w = sm(1.0, 0.45, r) * (ax > 0.035) * sm(P.get("lobe_top", -0.0600), P.get("lobe_top", -0.0600) - 0.005, y)
v = heal(v, w, P["lobe_its"])
jaw = np.concatenate([np.linspace(L[a], L[a + 1], 12) for a in (3, 4, 5, 6, 9, 10, 11, 12)]); w = sm(P.get("jaw_r", 0.015), 0.004, cKDTree(jaw).query(v)[0]) * (np.abs(v[:, 0]) < 0.068)
v = full(v, 0.8 * w, P.get("jaw_its", 14))
if P.get("cheek_its"): q = P.get("cheek", [0.047, -0.062, 0.020, 0.026]); v = full(v, 0.6 * np.exp(-0.5 * (((np.abs(v[:, 0]) - q[0]) / q[2]) ** 2 + ((v[:, 1] - q[1]) / q[3]) ** 2) ** 2) * sm(-0.085, -0.065, v[:, 2]) * sm(0.004, 0.013, cKDTree(v[(np.abs(v[:, 0]) > 0.064) & (v[:, 1] > -0.066) & (v[:, 1] < 0.01) & (v[:, 2] > -0.10) & (v[:, 2] < -0.048)]).query(v)[0]) * sm(0.008, 0.028, cKDTree(np.concatenate([np.linspace(L[a], L[a + 1], 8) for a in range(48, 59)])).query(v)[0]), P["cheek_its"])  # lower cheek
if P.get("lobe_up"): g = P["lobe_up"]; v[:, 1] += g[0] * 1e-3 * np.exp(-0.5 * (((v[:, 1] - g[1]) / 0.008) ** 2 + ((v[:, 2] - g[2]) / 0.011) ** 2)) * sm(0.050, 0.060, np.abs(v[:, 0]))  # rounder ear lobe
for s in (48, 54): v[:, 1] += P.get("smile_mm", 0.9) * 1e-3 * np.exp(-0.5 * ((v - L[s]) ** 2).sum(1) / 0.0075 ** 2)
# wing of the nose: the step to the cheek a little shallower
n, _ = normals(v); wing = np.array([0.0175, -0.0375]); g = np.exp(-0.5 * (((ax - wing[0]) / 0.0035) ** 2 + ((y - wing[1]) / 0.008) ** 2)) * (d > 0.0)
v = v + n * (g * P["wing_mm"] * 1e-3)[:, None]
if P.get("nostril_in"):  # nostrils closer together, so that the wing gets a wall of its own
    g = P["nostril_in"] * 1e-3 * np.exp(-0.5 * (((ax - 0.0125) / 0.0032) ** 2 + ((y - L[33][1] - 0.001) / 0.0055) ** 2)) * sm(0.0, 0.006, d); v[:, 0] -= np.sign(v[:, 0]) * g; ax = np.abs(v[:, 0])
for cx, cy, sx, sy, mm in P.get("puff", []):  # soft volumes, mm along the normal, both sides
    v = v + normals(v)[0] * (mm * 1e-3 * np.exp(-0.5 * (((ax - cx * 1e-3) / (sx * 1e-3)) ** 2 + ((v[:, 1] - cy * 1e-3) / (sy * 1e-3)) ** 2)) * sm(-0.03, 0.0, v[:, 2]))[:, None]
if P.get("ala_mm"):  # rounded wing and the groove behind it, lost in the smooth fit
    q = P.get("ala", [0.0145, -0.0365]); th = np.degrees(np.arctan2(y - q[1] + 0.001, ax - q[0] + 0.002)); r = np.hypot(ax - q[0] + 0.002, y - q[1] + 0.001); g = P.get("ala_out", 0.9) * np.exp(-0.5 * (((ax - q[0]) / 0.0028) ** 2 + ((y - q[1]) / 0.0034) ** 2)) - P.get("ala_groove", 0.8) * np.exp(-0.5 * ((r - P.get("ala_r", 0.0070)) / P.get("ala_w", 0.0016)) ** 2) * sm(-50, -10, th) * sm(80, 25, th)
    v = v + normals(v)[0] * (g * (d > 0.0) * P["ala_mm"] * 1e-3)[:, None]
if P.get("wing_its"): q = P.get("wing_heal", [0.0195, -0.0415, 0.0042, 0.0062]); w = np.exp(-0.5 * (((np.abs(v[:, 0]) - q[0]) / q[2]) ** 2 + ((v[:, 1] - q[1]) / q[3]) ** 2) ** 2) * (v[:, 2] > -0.01); v = heal(v, 0.8 * w, P["wing_its"])  # the end of the groove leaves a step beside the wing that catches the light
# nobody is symmetric: smooth offsets away from the lids and the lip line
c = rng.uniform([-0.07, -0.10, 0.0], [0.07, 0.06, 0.04], (14, 3)); a = rng.normal(0, 1, (14, 3)); F = np.zeros((N, 3))
for ci, ai in zip(c, a): F += np.exp(-0.5 * ((v - ci) ** 2).sum(1) / 0.017 ** 2)[:, None] * ai
eyes = z["eye"]; ed = np.min([np.linalg.norm(v - q[:3], axis=1) for q in eyes], 0)
lipd = cKDTree(L[60:68]).query(v)[0]
v += F * P["asym_mm"] * 1e-3 * (sm(0.022, 0.036, ed) * sm(0.004, 0.014, lipd) * sm(-0.045, -0.01, v[:, 2]))[:, None]
if P.get("ear_mm"):  # the smooth fitted ear gets a bowl, the ridge around it and the groove under the rim
    q = P.get("ear", [-0.0245, -0.0690, 0.0300, 0.0205, 0.25]); a, b = v[:, 1] - q[0], v[:, 2] - q[1]; a, b = a * np.cos(q[4]) + b * np.sin(q[4]), b * np.cos(q[4]) - a * np.sin(q[4]); rn = np.hypot(a / q[2], b / q[3]); th = np.arctan2(a, -b)
    nn = normals(v)[0]; side = sm(0.15, 0.55, nn[:, 0] * np.sign(v[:, 0])) * (np.abs(v[:, 0]) > 0.060) * sm(1.05, 0.95, rn); arc = sm(-1.0, -0.4, th)
    v[:, 0] += np.sign(v[:, 0]) * side * P["ear_mm"] * 1e-3 * (-1.0 * G(rn - 0.80, 0.07) * arc + 0.8 * G(rn - 0.60, 0.08) * arc - 2.4 * np.exp(-0.5 * (((a + 0.002) / 0.0085) ** 2 + ((b - 0.002) / 0.0065) ** 2)))
n, area = normals(v); front = sm(0.0, 0.35, n[:, 2]) * (v[:, 2] > -0.03)
x, y, d = v.T; ax = np.abs(x)
B = lambda cx, cy, sx, sy, s=(1, -1): sum(G(x - q * cx, sx) * G(y - cy, sy) for q in s)
tip, chin = L[30], L[8]
wob = sum(np.sin(v @ rng.normal(0, 90, 3) + rng.uniform(0, 6)) for _ in range(6)) / 6
O = {}
O["blood"] = np.clip((0.75 * B(0.036, -0.026, 0.015, 0.011) + 0.55 * B(0.047, -0.012, 0.012, 0.010) + 0.75 * G(x, 0.009) * G(y - tip[1], 0.008) + P.get("blood_wing", 0.40) * B(0.0155, -0.040, 0.0045, 0.006)
                      + 0.45 * G(x, 0.013) * G(y - chin[1] - 0.010, 0.010) + 0.22 * G(x, 0.030) * G(y - 0.05, 0.018)) * front + 0.8 * sm(0.066, 0.073, ax) * G(y + 0.018, 0.028) * (d < -0.01) + 0.10 * wob * front, 0, 1)
O["peach"] = np.clip((B(P.get("peach_x", 0.036), P.get("peach_y", -0.027), 0.0165, 0.0125) + 0.30 * G(x, 0.010) * G(y - tip[1], 0.008) + 0.25 * G(x, 0.013) * G(y - chin[1] - 0.010, 0.010)) * front, 0, 1)
O["socket"] = np.clip(sm(0.031, 0.0175, ed) * sm(0.012, 0.017, ed) * (0.55 + 0.75 * sm(-0.004, 0.006, y)) * front, 0, 1)
O["sallow"] = np.clip((0.55 * B(0.018, -0.056, 0.012, 0.010) + 0.4 * G(x, 0.045) * G(y - 0.045, 0.02) + 0.35 * B(0.042, -0.065, 0.014, 0.014)) * front, 0, 1)
O["under"] = np.clip(B(0.028, -0.0145, 0.0125, 0.0042) * front, 0, 1)
O["shine"] = np.clip((P.get("shine_nose", 1.0) * G(x, 0.009) * sm(-0.048, -0.030, y) * sm(0.03, 0.0, y) + 0.8 * G(x, 0.032) * G(y - 0.045, 0.018) + P.get("shine_eye", 0.55) * B(0.037, -0.018, 0.011, 0.007) + 0.6 * G(x, 0.010) * G(y - chin[1] - 0.012, 0.008) + 0.5 * G(x, 0.006) * G(y + 0.054, 0.004)) * front, 0, 1)
if P.get("glow"):  # dewy zones, wide and without an edge: cheekbones, tip of the nose, brow bone, [x, y, sx, sy, amount] in mm; x 0 = middle
    for cx, cy, sx, sy, q in P["glow"]: O["shine"] = np.maximum(O["shine"], q * B(cx * 1e-3, cy * 1e-3, sx * 1e-3, sy * 1e-3, (1, -1) if cx else (1,)) * front)
O["pores"] = np.clip(0.30 + (0.75 * B(0.026, -0.030, 0.013, 0.013) + 0.9 * G(x, 0.012) * G(y - tip[1], 0.013) + 0.35 * G(x, 0.03) * G(y - 0.045, 0.02) + 0.35 * G(x, 0.014) * G(y - chin[1] - 0.012, 0.010)) * front, 0, 1) * sm(0.0165, 0.023, ed)
O["lines"] = np.clip(0.85 * B(0.030, -0.0125, 0.013, 0.004) * front + 0.30 * G(x, 0.035) * G(y - 0.045, 0.02) * front + 0.45 * sm(-0.105, -0.125, y) * sm(-0.20, -0.17, y), 0, 1)
low = np.concatenate([z[k] for k in z if k.startswith("margin")]); O["wet"] = sm(0.0013, 0.0003, cKDTree(low).query(v)[0])
O["slit"] = sm(0.0011, 0.0002, cKDTree(np.concatenate([np.linspace(L[a], L[b], 20) for a, b in ((60, 61), (61, 62), (62, 63), (63, 64), (60, 67), (67, 66), (66, 65), (65, 64))])).query(v)[0])
sock = z["a_inner"] * (ed < 0.022); O["wet"] = np.maximum(O["wet"], sm(0.0, 0.5, sock)); z["a_inner"] = np.where(ed < 0.022, 0, z["a_inner"]).astype("f4"); z["a_liner"] = z["a_liner"] * (1 - 0.8 * sm(0.5, 0.0, np.min([np.abs(v[:, 0] - m[np.argmin(np.abs(m[:, 0])), 0]) for m in (z["margin0"], z["margin1"])], 0) / 0.005))
O["lipin"] = sm(0.0055, 0.0006, cKDTree(np.concatenate([np.linspace(L[a], L[a + 1], 20) for a in range(60, 67)])).query(v)[0])
O["earin"] = (np.abs(v[:, 0]) > 0.060) * sm(-0.105, -0.095, d) * sm(-0.040, -0.048, d) * sm(-0.068, -0.058, y) * sm(0.012, 0.004, y)
for k, q in O.items(): z["a_" + k] = q.astype("f4")
z["v"] = v.astype("f4")
# peach fuzz: short, pale, lying down and out; none on lips, lids and under the hair
c3 = v[tris].mean(1); q = z["a_lip"][tris].mean(1); qe = ed[tris].mean(1); w = area * (q < 0.05) * sm(0.016, 0.021, qe) * (c3[:, 2] > -0.055) * (c3[:, 1] > -0.115) * (c3[:, 1] < 0.078) * (z["a_inner"][tris].mean(1) < 0.05)
w *= 0.45 + 0.9 * sm(0.03, 0.06, np.abs(c3[:, 0])) + 0.5 * G(c3[:, 1] + 0.055, 0.006) * (np.abs(c3[:, 0]) < 0.022); K = P["fuzz"]
t = rng.choice(len(tris), K, p=w / w.sum()); b = rng.dirichlet([1, 1, 1], K); root = (v[tris[t]] * b[..., None]).sum(1); nn = unit((n[tris[t]] * b[..., None]).sum(1))
flow = np.stack([0.5 * np.sign(root[:, 0]) * sm(0.0, 0.03, np.abs(root[:, 0])), np.where(root[:, 1] > 0.03, 0.3, -1.0), np.full(K, -0.25)], 1) + rng.normal(0, 0.28, (K, 3)); flow = unit(flow - nn * (flow * nn).sum(1)[:, None])
ln = rng.uniform(0.0007, 0.0021, K) * (1 + 0.6 * sm(0.045, 0.065, np.abs(root[:, 0]))); s = np.linspace(0, 1, 5)[None, :, None]
z["fuzz"] = (root[:, None] + (flow[:, None] * s + nn[:, None] * (0.55 * s - 0.30 * s * s)) * ln[:, None, None]).astype("f4"); z["fuzz_r"] = (4.5e-6 * (1 - 0.8 * s[..., 0]) * np.ones((K, 1))).astype("f4")
# brows: looser towards the head, thinner tail
nl = int(z["n_lash"]); h, hr = z["hair"], z["hair_r"].copy(); h = h.copy(); h[:nl] = h[:nl, :1] + (h[:nl] - h[:nl, :1]) * P.get("lash", 1.22); hr[:nl] *= 1.2; keep = np.ones(len(h), bool); keep[nl:] = rng.uniform(size=len(h) - nl) < 0.88; hr[nl:] *= rng.uniform(0.6, 1.0, (len(h) - nl, 1)); z["hair"], z["hair_r"] = h[keep], hr[keep]
if "look" in P: z["look"] = np.array(json.dumps(P["look"]))
np.savez(WORK + "/" + OUT + ".npz", **z); print(OUT, "fuzz", K, "masks", {k: round(float(q.max()), 2) for k, q in O.items()})
