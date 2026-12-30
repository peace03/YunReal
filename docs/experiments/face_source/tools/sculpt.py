"""One sculpt for every head: warp 68 landmarks to the same designed proportions, subdivide, fit eyeballs, lid crease,
masks, lash and brow strands. The proportions are designed by hand (a young adult East Asian face that is nobody);
no photo is measured. python -I sculpt.py <face_source> <work> <in> <out> [params.json or {..}]"""
import json, sys
import numpy as np
from scipy.ndimage import label
from scipy.interpolate import CubicSpline, PchipInterpolator
from scipy.optimize import least_squares
from scipy.spatial import cKDTree
from scipy.spatial.distance import cdist

SRC, WORK, IN, OUT = sys.argv[1:5]
P = {"warp": 1.0, "sub": 2, "ball_mm": 15.0, "crease": 0.6, "crease_h": 4.3, "aegyo": 0.35, "T": {}, "seed": 3, "lid_gap": 0.35}
if len(sys.argv) > 5: P.update(json.loads(sys.argv[5]) if sys.argv[5].startswith("{") else json.load(open(sys.argv[5])))

ICT68 = [1225,1888,1052,367,1719,1722,2199,1447,966,3661,4390,3927,3924,2608,3272,4088,3443,268,493,1914,2044,1401,3615,4240,4114,2734,2509,978,4527,4942,4857,1140,2075,1147,4269,3360,1507,1542,1537,1528,1518,1511,3742,3751,3756,3721,3725,3732,5708,5695,2081,0,4275,6200,6213,6346,6461,5518,5957,5841,5702,5711,5533,6216,6207,6470,5517,5966]

# Target landmarks, mm, eye midpoint = origin, for the +x half. z only where the profile is designed.
N = np.nan
HALF = {  # index on the +x side: (x, y, z)
    16: (72, 0, N), 15: (71, -20, N), 14: (66.5, -38, N), 13: (60.5, -55, N), 12: (50.5, -72.5, N), 11: (37.5, -87, N), 10: (25, -95, N), 9: (12.5, -99, N),
    26: (54.5, 22.5, N), 25: (47, 26.3, N), 24: (36, 27.0, N), 23: (24, 26.0, N), 22: (13, 24.6, N),
    35: (11.3, -44.5, N), 34: (5.5, -45.3, N),
    45: (46.0, 0.8, N), 44: (39.6, 4.2, N), 43: (27.6, 4.7, N), 42: (17.0, -3.6, N), 47: (26.5, -5.5, N), 46: (38.6, -4.7, N),
    54: (21.8, -65.3, N), 53: (14, -62.0, N), 52: (5.2, -59.5, N), 55: (14.5, -72.0, N), 56: (8.2, -75.4, N),
    64: (19.8, -65.3, N), 63: (9, -66.3, N), 65: (9, -66.7, N)}
MID = {8: (0, -100.5, 26.5), 27: (0, 1.5, 24.5), 28: (0, -9.5, 30), 29: (0, -20, 36.8), 30: (0, -32, 44), 33: (0, -45.7, 33.5),
       51: (0, -60.4, 37.5), 57: (0, -76.2, 34.5), 62: (0, -66.9, N), 66: (0, -67.2, N)}
MIRROR = dict(zip(range(17), range(16, -1, -1))) | dict(zip(range(17, 27), range(26, 16, -1))) | {31: 35, 32: 34} | \
    {36: 45, 37: 44, 38: 43, 39: 42, 40: 47, 41: 46, 48: 54, 49: 53, 50: 52, 59: 55, 58: 56, 60: 64, 61: 63, 67: 65}


def targets():
    t = np.full((68, 3), N)
    h = {**HALF, **{int(k): v for k, v in P["T"].items() if int(k) in HALF}}
    m = {**MID, **{int(k): v for k, v in P["T"].items() if int(k) in MID}}
    for i, p in m.items(): t[i] = [N if a is None else a for a in p]
    for i, p in h.items(): t[i] = [N if a is None else a for a in p]
    for a, b in MIRROR.items():
        if b in h: t[a] = t[b] * [-1, 1, 1]
    return t * 1e-3


def pick(v, xy, zmin=-1.0):
    d = np.hypot(v[:, 0] - xy[0], v[:, 1] - xy[1]) - 0.15 * v[:, 2]
    return int(np.argmin(np.where(v[:, 2] > zmin, d, 9)))


def landmarks(z, v):
    if IN.startswith("ict"): return [(np.array([i]), np.array([1.0])) for i in ICT68]
    if IN.startswith("gnm"):
        inv = np.full(20000, -1); inv[z["used"]] = np.arange(len(z["used"]))
        out = []
        for l in open(SRC + "/gnm/head_sparse_68.txt"):
            a = np.array(l.split(), float)
            if len(a) == 6: out.append((inv[a[0::2].astype(int)], a[1::2] / a[1::2].sum()))
        return out
    if IN == "j4b":  # same vertex ids as hm08, moved and refined by the engine
        m = np.load(WORK + "/mpfb_ea.npz"); inv = np.full(int(z["used"].max()) + 1, -1); inv[z["used"]] = np.arange(len(z["used"]))
        return [(inv[m["used"][i]], w) for i, w in landmarks_hm08(m, m["v"].astype("f8"))]
    return landmarks_hm08(z, v)


def landmarks_hm08(z, v):
    # hm08 topology: vertex ids chosen on the mesh (+x side, midline), mirrored by position
    side = {16: (70, 0), 15: (69, -20), 14: (64, -38), 13: (57, -55), 12: (47, -70), 11: (36, -83), 10: (24, -91), 9: (12, -94.5),
            26: (52, 16), 25: (45, 23), 24: (35, 25), 23: (22, 24), 22: (12, 22), 35: (9.5, -42.5), 34: (5, -43.8),
            54: (21.5, -62.4), 53: (13, -56.2), 52: (5, -53.2), 55: (13, -69.6), 56: (7, -72), 64: (19.5, -62.4), 63: (8, -61.2), 65: (8, -63.8)}
    ids = {45: 6805, 44: 6790, 43: 6838, 42: 6886, 47: 7762, 46: 6817}  # inner rim of the lids
    mid = {8: 5171, 27: 132, 28: 135, 29: 164, 30: 294, 33: 343, 51: 455, 57: 496, 62: 474, 66: 493}
    inv = np.full(20000, -1); inv[z["used"]] = np.arange(len(z["used"]))
    out = [None] * 68
    for k, i in {**ids, **mid}.items(): out[k] = inv[i]
    for k, xy in side.items(): out[k] = pick(v, np.array(xy) * 1e-3)
    tree = cKDTree(v)
    for a, b in MIRROR.items():
        if out[a] is None and out[b] is not None: out[a] = int(tree.query(v[out[b]] * [-1, 1, 1])[1])
    return [(np.array([i]), np.array([1.0])) for i in out]


def rbf(src, d, x, lam=1e-4):
    k = cdist(src, src) + 0; n = len(src); q = np.c_[np.ones(n), src]
    a = np.block([[-k - lam * np.eye(n), q], [q.T, np.zeros((4, 4))]])
    w = np.linalg.solve(a, np.r_[d, np.zeros(4)])
    out = np.zeros(len(x))
    for i in range(0, len(x), 20000):
        out[i:i + 20000] = -cdist(x[i:i + 20000], src) @ w[:n] + np.c_[np.ones(len(x[i:i + 20000])), x[i:i + 20000]] @ w[n:]
    return out


def subdivide(v, f, attrs):
    """Catmull-Clark, smooth boundary rule."""
    tri = f[:, 3] < 0
    loops = np.concatenate([np.c_[f[:, k], np.where(tri & (k == 2), f[:, 0], f[:, (k + 1) % 4])] for k in range(4)])
    fid = np.tile(np.arange(len(f)), 4); ok = np.concatenate([np.ones(len(f), bool)] * 3 + [~tri])
    n = np.where(tri, 3, 4)[:, None]
    fmean = lambda a: (a[f[:, :3]].sum(1) + np.where(tri[:, None], 0, a[f[:, 3]])) / n
    e = np.sort(loops, 1); key = e[:, 0].astype("i8") * len(v) + e[:, 1]
    uk, inv = np.unique(key[ok], return_inverse=True); full = np.full(len(key), -1); full[ok] = inv
    ev = np.c_[uk // len(v), uk % len(v)]; cnt = np.bincount(inv, minlength=len(uk)); bnd = cnt == 1
    nv, nf, ne = len(v), len(f), len(uk)
    fp = fmean(v)
    esum = np.zeros((ne, 3)); np.add.at(esum, inv, fp[fid[ok]])
    mid = v[ev].mean(1); ep = np.where(bnd[:, None], mid, (v[ev].sum(1) + esum) / (2 + cnt[:, None]))
    val = np.bincount(ev.ravel(), minlength=nv).astype(float); val[val == 0] = 1
    R = np.zeros((nv, 3)); np.add.at(R, ev[:, 0], mid); np.add.at(R, ev[:, 1], mid); R /= val[:, None]
    F = np.zeros((nv, 3)); c = np.zeros(nv)
    for k in range(4):
        m = f[:, k] >= 0; np.add.at(F, f[m, k], fp[m]); np.add.at(c, f[m, k], 1)
    F /= np.maximum(c, 1)[:, None]
    vp = (F + 2 * R + (val[:, None] - 3) * v) / val[:, None]
    isb = np.zeros(nv, bool); isb[ev[bnd].ravel()] = True
    B = np.zeros((nv, 3)); bc = np.zeros(nv); np.add.at(B, ev[bnd][:, 0], v[ev[bnd][:, 1]]); np.add.at(B, ev[bnd][:, 1], v[ev[bnd][:, 0]]); np.add.at(bc, ev[bnd].ravel(), 1)
    vp[isb] = np.where((bc[isb] == 2)[:, None], 0.75 * v[isb] + 0.125 * B[isb], v[isb])
    E = full.reshape(4, -1).T + nv; FP = np.arange(nf) + nv + ne; q = []
    for k in range(4):
        m = f[:, k] >= 0; prev = np.where(tri & (k == 0), E[:, 2], E[:, k - 1])
        q.append(np.c_[f[m, k], E[m, k], FP[m], prev[m]])
    out = {k: np.r_[a, a[ev].mean(1), fmean(a[:, None])[:, 0]] for k, a in attrs.items()}
    return np.r_[vp, ep, fp], np.concatenate(q), out


def normals(v, f):
    t = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]])
    fn = np.cross(v[t[:, 1]] - v[t[:, 0]], v[t[:, 2]] - v[t[:, 0]]); n = np.zeros_like(v)
    for k in range(3): np.add.at(n, t[:, k], fn)
    return n / np.maximum(np.linalg.norm(n, axis=1), 1e-12)[:, None], t


def spline(p, n=24, closed=True):
    p = np.asarray(p); m = len(p); t = np.linspace(0, 1, n, endpoint=False)[:, None]; out = []
    for i in range(m if closed else m - 1):
        a, b, c, d = (p[(i + k) % m] if closed else p[np.clip(i + k, 0, m - 1)] for k in (-1, 0, 1, 2))
        out.append(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t ** 2 + (3 * b - a - 3 * c + d) * t ** 3))
    return np.concatenate(out + ([] if closed else [p[-1:]]))


def signed(xy, poly):
    """Signed distance to a closed polygon, positive inside."""
    d = cKDTree(poly).query(xy)[0]; a, b = poly, np.roll(poly, -1, 0); ins = np.zeros(len(xy), bool)
    for (x0, y0), (x1, y1) in zip(a, b):
        c = (y0 > xy[:, 1]) != (y1 > xy[:, 1])
        if c.any(): ins[c] ^= xy[c, 0] < (x1 - x0) * (xy[c, 1] - y0) / (y1 - y0) + x0
    return np.where(ins, d, -d)


sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
G = lambda x, s: np.exp(-0.5 * (x / s) ** 2)


def off_ball(v, e, lo, hi, deep):
    """mm; every radius below hi is squeezed into lo..hi in the same order, so nothing in front of the eyeball passes anything else. The lining (deep 0 at the lid rim .. 1) closes the
    socket right across the opening: it dives into the opaque ball instead, also in order."""
    d = v - e[:3]; r = np.linalg.norm(d, axis=1); x = (r - e[3]) * 1e3; q = lambda x, lo, hi: np.where(x < hi, lo + (hi - lo) * np.exp(np.minimum(x - hi, 0) / (hi - lo)), x); g = q(x, lo, hi); g = g + deep * sm(9, 4, x) * (np.where(x > -4, -1.2 - 2.8 * np.exp(-(x + 4) / 2.8), x) - g); w = sm(-0.1, 0.25, d[:, 2] / np.maximum(r, 1e-6)); return e[:3] + d * (1 + w * (g - x) * 1e-3 / np.maximum(r, 1e-6))[:, None]


def features(v, L, eyes, n, inner, F, signed, spline):
    """Small volumes on the finished shape, all in mm: sides of the bridge go back in depth only (front and side outline stay), roll and furrow under the eye, fuller lips, recessed inner corners."""
    v = v.copy(); mm = 1e-3; ax, y = np.abs(v[:, 0]), v[:, 1]; out = (inner < 0.02) * (v[:, 2] > -0.02); mid = np.interp(-y, -L[27:31, 1], L[27:31, 0]); a = np.abs(v[:, 0] - mid) / mm; Y = y / mm; dz = np.zeros(len(v)); dn = np.zeros(len(v))
    for x0, sx, y0, y1, fade, amt in F.get("bridge", []): dz -= amt * G(a - x0, sx) * sm(y1 - fade, y1 + fade, Y) * sm(y0 + fade, y0 - fade, Y)  # from, to (downwards)
    for e, ids in zip(eyes, ([42, 43, 44, 45, 46, 47], [39, 38, 37, 36, 41, 40])):
        c = spline(L[ids][:, :2]); s = np.sign(e[0]); near = (v[:, 0] * s > 0.008) & (np.linalg.norm(v - e[:3], axis=1) < 0.034); u = (v[:, 0] * s - abs(L[ids[0], 0])) / (abs(L[ids[3], 0]) - abs(L[ids[0], 0])); low = np.interp(u, [0, 0.33, 0.74, 1], [L[ids[k], 1] for k in (0, 5, 4, 3)]); h = (low - y) / mm
        if F.get("roll"): r = F["roll"]; al = sm(-0.02, 0.30, u) * sm(1.08, 0.78, u); w = near * (h > 0); dn += w * al * (r["mm"] * G(h - r["at"] + 1.2 * (2 * u - 1) ** 2, r["s"]) - r["furrow"] * G(h - r["furrow_at"] + 1.6 * (2 * u - 1) ** 2, r["furrow_s"]))
        if F.get("corner"): q = F["corner"]; dz -= near * (v[:, 2] > e[2]) * q["mm"] * sm(0.0, q["soft"], signed(v[:, :2], c) / mm) * sm(q["to"], q["to"] - 0.10, u)  # the tissue in the inner corner lies behind the lids, the white reaches further in
    for x0, y0, sx, sy, amt in F.get("puff", []): dn += amt * sum(G(v[:, 0] / mm - s * x0, sx) for s in ((1, -1) if x0 else (1,))) * G(Y - y0, sy)
    d = np.where(out > 0, 1.0, np.exp(-inner * 3) * (v[:, 2] > -0.02)); v += n * (dn * d * mm)[:, None]; v[:, 2] += dz * d * mm; return v


def clear(d, r, ball, gap_mm):
    """Distance the lid keeps from the ball centre: over the cornea bulge (same profile as shading.uv_ball) plus a gap."""
    a = np.arccos(np.clip(d[:, 2] / np.maximum(r, 1e-9), -1, 1)); return ball * (1 + 0.03 * np.exp(-(a / 0.38) ** 4)) + gap_mm * 1e-3


def zbuffer(v, tris, lo, hi, step):
    nx, ny = ((hi - lo) / step).astype(int) + 1
    buf = np.full((ny, nx), -1.0)
    p = v[tris]; m = (p[:, :, 0].max(1) > lo[0]) & (p[:, :, 0].min(1) < hi[0]) & (p[:, :, 1].max(1) > lo[1]) & (p[:, :, 1].min(1) < hi[1])
    for a in p[m]:
        x0, y0 = np.maximum(np.ceil((a[:, :2].min(0) - lo) / step), 0).astype(int); x1, y1 = np.minimum(np.floor((a[:, :2].max(0) - lo) / step), [nx - 1, ny - 1]).astype(int)
        if x1 < x0 or y1 < y0: continue
        X, Y = np.meshgrid(lo[0] + np.arange(x0, x1 + 1) * step, lo[1] + np.arange(y0, y1 + 1) * step)
        d = (a[1, 1] - a[2, 1]) * (a[0, 0] - a[2, 0]) + (a[2, 0] - a[1, 0]) * (a[0, 1] - a[2, 1])
        if abs(d) < 1e-14: continue
        u = ((a[1, 1] - a[2, 1]) * (X - a[2, 0]) + (a[2, 0] - a[1, 0]) * (Y - a[2, 1])) / d
        w = ((a[2, 1] - a[0, 1]) * (X - a[2, 0]) + (a[0, 0] - a[2, 0]) * (Y - a[2, 1])) / d
        q = 1 - u - w; ins = (u >= -1e-6) & (w >= -1e-6) & (q >= -1e-6)
        zz = np.where(ins, u * a[0, 2] + w * a[1, 2] + q * a[2, 2], -1.0)
        s = buf[y0:y1 + 1, x0:x1 + 1]; np.maximum(s, zz, out=s)
    return buf


def shape(p):
    """Ears closer to the head, slimmer neck, narrower nose wings: the same amounts for every source."""
    p = p.copy(); x, y, z = p.T; s = np.sign(x); ax = np.abs(x)
    w = sm(-0.012, -0.034, z) * sm(-0.105, -0.095, z) * sm(-0.078, -0.052, y) * sm(0.042, 0.026, y); x0 = 0.0715
    p[:, 0] = np.where(ax > x0, s * (x0 + (ax - x0) * (1 - w * P.get("ear_in", 0.42))), x)
    w = sm(-0.072, -0.120, y) * sm(0.006, -0.02, z + 0.25 * np.maximum(-0.1 - y, 0)) * sm(-0.27, -0.19, y); w = np.maximum(w, sm(-0.112, -0.135, y) * sm(-0.27, -0.19, y))
    p[:, 0] *= 1 - w * P.get("neck_x", 0.17); p[:, 2] += w * P.get("neck_z", 0.10) * (-0.045 - z)
    w = G(y + 0.040, 0.0085) * sm(0.004, 0.012, z) * sm(0.026, 0.017, ax); p[:, 0] *= 1 - w * P.get("nose_in", 0.08)
    return p


def main():
    rng = np.random.default_rng(P["seed"])
    z = np.load(WORK + "/" + IN + ".npz"); v = z["v"].astype("f8"); f = z["f"]
    lm = landmarks(z, v); L = np.array([(v[i] * w[:, None]).sum(0) for i, w in lm])
    parts = {k: z[k].astype("f8") for k in z.files if k.startswith("p_") and k.endswith("_v")}
    engine = IN == "j4b"
    if not engine:
        T = targets()
        for i in P.get("free", []): T[i] = N
        browline = T[17:27, :2].copy(); T[17:27] = L[17:27] + 0.4 * (T[17:27] - L[17:27])  # hair line, not bone
        T = np.where(np.isnan(T), N, L + P["warp"] * (T - L))
        if "edit" in P:  # keep the source's own face: even out left and right, then move single landmarks by some mm (+x side, mirrored)
            M = np.array([MIRROR.get(i, {b: a for a, b in MIRROR.items()}.get(i, i)) for i in range(68)]); w = np.full(68, P.get("sym", 0.8)); w[36:] = 1.0
            T = L + w[:, None] * (0.5 * (L + L[M] * [-1, 1, 1]) - L)
            for i, d in P["edit"].items():
                T[int(i)] += np.array(d) * 1e-3
                if M[int(i)] != int(i): T[M[int(i)]] += np.array(d) * [-1e-3, 1e-3, 1e-3]
        far = np.where((v[:, 2] < -0.055) | (v[:, 1] > 0.085) | (v[:, 1] < -0.15))[0]
        far = far[np.linspace(0, len(far) - 1, 140).astype(int)]
        allp = np.concatenate([v] + list(parts.values())); D = np.zeros_like(allp)
        for ax in range(3):
            ok = ~np.isnan(T[:, ax]); s = np.r_[L[ok], v[far]]; d = np.r_[(T - L)[ok, ax], np.zeros(len(far))]
            D[:, ax] = rbf(s, d, allp)
        allp += D; v = allp[:len(v)]; o = len(v)
        allp = shape(allp)
        if P.get("lobe_in"): w = z["ear"].astype("f8") * sm(-0.022, -0.040, v[:, 1]); allp[:len(v), 0] -= np.sign(v[:, 0]) * w * P["lobe_in"] * 1e-3; allp[:len(v), 2] -= w * P["lobe_in"] * 0.8e-3  # under the hair
        v = allp[:len(v)]
        for k in parts: parts[k] = allp[o:o + len(parts[k])]; o += len(parts[k])
        L = np.array([(v[i] * w[:, None]).sum(0) for i, w in lm])
    if not engine: L[17:27, :2] = browline
    # eyeballs
    eyes = []
    for s, ids in ((1, [42, 43, 44, 45, 46, 47]), (-1, [39, 38, 37, 36, 41, 40])):
        m = L[ids]; r = P["ball_mm"] * 1e-3; cx = m[:, 0].min() * 0.5 + m[:, 0].max() * 0.5
        q = m[[1, 2, 4, 5]]  # lids, not corners
        res = least_squares(lambda c: np.linalg.norm(q - [cx, c[0], c[1]], axis=1) - r - P["lid_gap"] * 1e-3, [m[:, 1].mean(), m[:, 2].mean() - r])
        eyes.append([cx, res.x[0], res.x[1], r])
    eyes = np.array(eyes)
    if engine: eyes = z["fit"][:, 10:14]  # the engine's own eyeballs
    attrs = {"inner": (z["inner"].astype("f8") if "inner" in z.files else np.zeros(len(v)))}
    for _ in range(0 if engine else P["sub"]): v, f, attrs = subdivide(v, f, attrs)
    if P.get("lining"):  # how deep in the lining: rings from the skin
        q = f[f[:, 3] >= 0]; E = np.concatenate([f[:, [0, 1]], f[:, [1, 2]], q[:, [2, 3]], q[:, [3, 0]]]); deep = np.where(attrs["inner"] > 0.02, 99.0, 0.0); K = P.get("dive", 10)
        for _ in range(K): np.minimum.at(deep, E[:, 0], deep[E[:, 1]] + 1); np.minimum.at(deep, E[:, 1], deep[E[:, 0]] + 1)
        deep = sm(0, K, deep)
    # lids: off the ball, then crease and lower roll
    if not engine:
        for e, ids in zip(eyes, ([42, 43, 44, 45, 46, 47], [39, 38, 37, 36, 41, 40])):
            hole = signed(v[:, :2], spline(L[ids][:, :2])) > 0.0012  # socket lining seen through the opening goes behind the ball
            if not P.get("lining"): behind = hole & (np.linalg.norm(v - e[:3], axis=1) < e[3] + 0.004); v[behind, 2] = np.minimum(v[behind, 2], e[2] - 0.002)
            if P.get("lining"): v = off_ball(v, e, P["lid_gap"] * 0.6, P["lid_gap"] * 2, deep)
            for _ in range(0 if P.get("lining") else 2):
                d = v - e[:3]; r = np.linalg.norm(d, axis=1); need = clear(d, r, e[3], P["lid_gap"])
                m = (r < need) & (d[:, 2] > 0.15 * r); v[m] = e[:3] + d[m] / r[m, None] * need[m, None]
            n, _ = normals(v, f); a, b = L[ids[0]], L[ids[3]]; u = np.clip((v[:, 0] - a[0]) / (b[0] - a[0]), -0.6, 1.6)
            top = np.interp(u, [0, 0.36, 0.76, 1], [L[ids[0]][1], L[ids[1]][1], L[ids[2]][1], L[ids[3]][1]])
            bot = np.interp(u, [0, 0.33, 0.74, 1], [L[ids[0]][1], L[ids[5]][1], L[ids[4]][1], L[ids[3]][1]])
            if P.get("smooth_crease"):  # one curve instead of three straight pieces
                top = PchipInterpolator([0, 0.36, 0.76, 1], [L[ids[k]][1] for k in range(4)])(np.clip(u, 0, 1)); top = 0.5 * top + 0.5 * CubicSpline([0, 0.36, 0.76, 1], [L[ids[k]][1] for k in range(4)])(np.clip(u, 0, 1))
            along = sm(-0.12, 0.2, u) * sm(1.2, 0.92, u); front = (v[:, 2] > e[2]) & (n[:, 2] > 0.0)
            h = (P["crease_h"] * (0.42 + 0.58 * sm(-0.05, 0.42, u))) * 1e-3; y = v[:, 1] - top - h
            dv = -P["crease"] * G(y, 0.00042) + 0.45 * P["crease"] * G(y - 0.0014, 0.0011)
            low = v[:, 1] - bot + 0.0036
            dv = dv * along + P["aegyo"] * (G(low, 0.0016) - 0.7 * G(low + 0.0042, 0.0012)) * sm(0.0, 0.3, u) * sm(1.1, 0.7, u)
            v += n * (dv * front * 1e-3)[:, None]
            if P.get("lining"): v = off_ball(v, e, 0.14, 0.42, deep); continue
            d = v - e[:3]; r = np.linalg.norm(d, axis=1); need = clear(d, r, e[3], 0.28); m = (r < need) & (d[:, 2] > 0.15 * r) & ~hole; v[m] = e[:3] + d[m] / r[m, None] * need[m, None]
    if P.get("feat"): v = features(v, L, eyes, normals(v, f)[0], attrs["inner"], P["feat"], signed, spline)
    n, tris = normals(v, f)
    margin, liner, cuts = [], [], []
    for e in eyes:
        lo = e[:2] - [0.02, 0.011]; hi = e[:2] + [0.02, 0.013]; step = 0.0001
        buf = zbuffer(v, tris, lo, hi, step); X, Y = np.meshgrid(lo[0] + np.arange(buf.shape[1]) * step, lo[1] + np.arange(buf.shape[0]) * step)
        rr = e[3] ** 2 - (X - e[0]) ** 2 - (Y - e[1]) ** 2; zb = np.where(rr > 0, e[2] + np.sqrt(np.maximum(rr, 0)), -1)
        lab, _ = label(zb > buf); c = lab[int((e[1] - lo[1]) / step), int((e[0] - lo[0]) / step)]
        if c == 0: print("closed eye?", IN); continue
        op = lab == c; cols = np.where(op.any(0))[0]; xs = lo[0] + cols * step
        up = lo[1] + step * (op.shape[0] - 1 - op[::-1, cols].argmax(0)); dn = lo[1] + step * op[:, cols].argmax(0)
        zat = lambda x, y, e=e: e[2] + np.sqrt(np.maximum(e[3] ** 2 - (x - e[0]) ** 2 - (y - e[1]) ** 2, 1e-6))
        cuts.append((e, xs, up, dn, zat)); margin.append(np.c_[xs, dn, zat(xs, dn)]); liner.append(np.c_[xs, up, zat(xs, up) + 0.0004])
    # masks
    xy = v[:, :2]; front = sm(0.0, 0.35, n[:, 2]) * (v[:, 2] > -0.02)
    lo_ = L[48:60, :2].copy()
    for i, d in P.get("lip_line", {}).items(): lo_[int(i) - 48] += np.array(d) * 1e-3  # painted outline only, mm
    lip = signed(xy, spline(lo_)) + 0.0004; near = (np.abs(v[:, 0]) < 0.03) & (v[:, 1] < -0.045) & (v[:, 1] > -0.09) & (v[:, 2] > -0.03)
    A = {"lip": sm(*[q * 1e-3 for q in P.get("lip_soft", [-1.4, 1.6])], lip) * near}
    ch = lambda cx, cy, sx, sy: sum(G(v[:, 0] - s * cx, sx) * G(v[:, 1] - cy, sy) for s in (1, -1)) * front
    nose, chin = L[30], L[8]
    A["flush"] = np.clip(0.9 * ch(0.036, -0.030, 0.014, 0.011) + 0.55 * G(v[:, 0], 0.011) * G(v[:, 1] - nose[1], 0.009) * front + 0.3 * G(v[:, 0], 0.014) * G(v[:, 1] - chin[1] - 0.008, 0.01) * front
                         + 0.7 * sm(0.066, 0.074, np.abs(v[:, 0])) * G(v[:, 1] + 0.02, 0.03) * (v[:, 2] < -0.01), 0, 1)
    A["oil"] = np.clip(G(v[:, 0], 0.012) * sm(-0.05, -0.02, v[:, 1]) + G(v[:, 0], 0.03) * G(v[:, 1] - 0.045, 0.02) + 0.5 * G(v[:, 0], 0.012) * G(v[:, 1] - chin[1] - 0.01, 0.008), 0, 1) * front
    A["pore"] = np.clip(ch(0.026, -0.030, 0.014, 0.014) + G(v[:, 0], 0.014) * G(v[:, 1] - nose[1], 0.014) * front + 0.35, 0, 1)
    eye_d = np.min([np.linalg.norm((v - e[:3]) * [0.62, 1, 0.6], axis=1) for e in eyes], 0)
    edge = cKDTree(np.concatenate([zz for zz in liner])).query(v)[0] if liner else np.full(len(v), 1.0)
    A["liner"] = sm(P.get("liner_mm", 1.15) * 1e-3, 0.0002, edge)
    A["lid"] = sm(0.0185, 0.0125, eye_d) * front; A["inner"] = attrs["inner"]
    # lashes and brows (strands of 8 points)
    st, sr = [], []

    def strand(root, d0, bend, length, w, k=8):
        t = np.linspace(0, 1, k)[:, None]; p = root + (d0 * t + bend * t ** 2) * length
        st.append(p); sr.append(w * (1 - 0.85 * t[:, 0]))

    lid_report = []
    for e, xs, up, dn, zat in cuts:
        s = np.sign(e[0]); lid_report.append((round(float(1000 * np.ptp(xs)), 1), round(float(1000 * (up - dn).max()), 1)))
        x0, x1 = xs.min(), xs.max(); tin = lambda x: (x - x0) / (x1 - x0) if s > 0 else (x1 - x) / (x1 - x0)
        clump = rng.uniform(0.05, 0.985, 34)
        for cnt, yy, L0, up_s in ((int(105 * P.get("lashes", 1)), up, 6.6e-3, 1), (44, dn, 3.0e-3, -1)):
            for t in np.sort(rng.uniform(0.05, 0.985, cnt)):
                tc = clump[np.argmin(np.abs(clump - t))]; x = x0 + t * (x1 - x0); u = tin(x); y = np.interp(x, xs, yy); r0 = np.array([x, y + up_s * 0.0003, zat(x, y) + 0.0004])
                fan = (u - 0.42) * 1.35 * s + rng.normal(0, 0.07) + (tc - t) * 9.0; ln = L0 * (0.55 + 0.5 * sm(0.0, 0.75, u)) * rng.uniform(0.72, 1.08)
                d0 = np.array([fan * 0.55, -0.34, 1.0]) if up_s > 0 else np.array([fan * 0.6, -0.45, 0.8]); d0 /= np.linalg.norm(d0)
                bend = np.array([fan * 0.35, 0.74, -0.16]) if up_s > 0 else np.array([fan * 0.2, 0.02, -0.1])
                strand(r0, d0, bend, ln, 7.5e-5 if up_s > 0 else 4.0e-5)
    nl = len(st)
    ok = np.where((n[:, 2] > 0.1) & (v[:, 2] > -0.02) & (v[:, 1] > 0.008) & (v[:, 1] < 0.045))[0]; tr = cKDTree(xy[ok])
    for s, ids in ((1, [22, 23, 24, 25, 26]), (-1, [21, 20, 19, 18, 17])):
        c = spline(L[ids][:, :2] - [0, P.get("brow_down", 0.004)], 20, False); al = np.linspace(0, 1, len(c))
        for _ in range(P.get("brows", 760)):
            t = rng.beta(*P.get("brow_beta", (1.1, 1.15))) * 0.97 + 0.01; q = np.array([np.interp(t, al, c[:, k]) for k in (0, 1)]); th = 0.0038 * np.interp(t, [0, 0.12, 0.5, 0.8, 1], P.get("brow_th", [0.7, 1, 0.95, 0.55, 0.12])); h = np.clip(rng.normal(0, 0.45), -1, 1)
            if rng.uniform() > np.interp(t, [0, 0.12, 0.3, 1], [0.3, 0.7, 1, 1]): continue
            q[1] += h * th; i = ok[tr.query(q)[1]]; r0 = np.array([q[0], q[1], v[i, 2]]); nn = n[i]
            a = np.interp(t, [0, 0.15, 0.5, 1], [1.25, 0.75, 0.32, -0.12]) - 0.45 * h * np.interp(t, [0, 1], [0.3, 1]) + rng.normal(0, 0.12)
            d0 = np.array([np.cos(a) * s, np.sin(a), 0]); d0 -= nn * (d0 @ nn); d0 /= np.linalg.norm(d0)
            strand(r0, d0 + nn * 0.22, -nn * 0.24 + np.array([0.12 * s, -0.1, 0]), rng.uniform(0.0045, 0.0078), 4.0e-5)
    out = {"v": v.astype("f4"), "f": f.astype("i4"), "eye": eyes.astype("f4"), "lm": L, "hair": np.array(st, "f4"), "hair_r": np.array(sr, "f4"), "n_lash": nl}
    if engine: out["fit"] = z["fit"]
    out.update({"a_" + k: a.astype("f4") for k, a in A.items()})
    for k, p in parts.items(): out[k] = p.astype("f4"); out[k[:-1] + "f"] = z[k[:-1] + "f"]
    for i, m in enumerate(margin): out["margin%d" % i] = m; out["upper%d" % i] = liner[i]
    np.savez(WORK + "/" + OUT + ".npz", **out)
    print(OUT, len(v), "verts; eye opening w,h mm", lid_report, "ball z", np.round(eyes[:, 2] * 1000, 1), "lm face h", round(1000 * (L[27, 1] - L[8, 1]), 1))


main()
