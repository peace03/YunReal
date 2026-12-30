"""Own hair groom, no simulation and no downloaded data: front, side and back roots are combed away from the parting, over the dome of
the skull and down a column beside the face. Three levels of clumping (large locks, mid strands, flyaways), tapered uneven ends, a thinned
hairline with baby hair, and thin wisps over the forehead. Nothing may hang in front of the eyes, also not when seen from the side.
python -I hair_layers.py <work> <in> <out> [params json]   -> adds groom (strand, point, xyz), groom_r, groom_dull (metres, Y up, +Z front)"""
import json, sys
import numpy as np
from scipy.ndimage import gaussian_filter, map_coordinates
from scipy.spatial import cKDTree

WORK, IN, OUT = sys.argv[1:4]
P = {"seed": 7, "strands": 115000, "large": 260, "mid": 3000, "part_x": 0.004, "part_wave": 0.0012, "part_gap": 0.0006, "loft": 0.0070, "thick": 0.0070, "rise": 0.36, "end": -0.098, "end_front": -0.084, "layer": 0.036, "curl": 0.016,
     "open": 57, "squeeze": 1.45, "pull_large": 0.50, "pull_mid": 0.74, "fly": 0.030, "wave": 0.0016, "twist": 0.5, "radius_um": 40, "tip": 0.22, "baby": 3500, "wisps": 1, "wisp_n": 1.7, "clear_y": 0.022, "clear_deg": 53, "dull_mm": 48,
     # tucked behind the ears (0 = off, the older groom): opening angle by height, droop over the temple, share of loose locks left (+x) and right (-x)
     "tuck": 0, "tuck_y": [0.012, -0.020, -0.050, -0.095], "tuck_deg": [97, 100, 92, 80], "tuck_pow": 1.0, "droop": 25, "press": 0.6, "lift0": 0.22, "stray": 0.0, "loose": [0.05, 0.20], "flare": 0.0, "rag": 1.0, "hairline_up": 0.0, "part_light": 0.45, "crown": 0, "burn": 0,
     # uneven ends: longest overshoot, mean shortening of locks and of single strands (metres), sideways drift of the tips (radians); clean = no strand across the ear
     "cut": 0.012, "lock_short": 0.0, "strand_short": 0.0035, "tip_drift": 0.0, "over_ear": 0,  # 1 all strands pass just over the ear, 1.2 spread upwards by 0.2 rad
      "gravity": 0.0, "sideburn": 0, "ear_clean": 0,
     # share of the locks along the front hairline (left +x, right -x) that fall free before the ear and frame the cheek; how far forward (radians), how much shorter (metres)
     "frame": [0, 0], "frame_fwd": 0.10, "frame_up": 0.022,
     # height at the roots (metres), growing with the distance from the parting (from, to) and behind its end, where strands of both sides cover each other; so the crown rises and no notch opens over the parting
     "part_end": -0.112, "vol": 0.0, "vol_ramp": [0.002, 0.035], "vol_front": 0.4, "vol_side": 0.0, "vol_fade": [0.15, 0.85], "vol_back": 1.0, "short_max": 9.0,
     # shell: json with the outlines of the hair seen from the front and the sides; strands fill the room between scalp and outline. sweep = how far sideways, then forwards (degrees) and above the ear (degrees) the curve is pulled; curtain = tips from, to azimuth, from, to height, lift off the forehead (mm)
     "shell": None, "curtain_rag": 0.0, "front_mm": 9.0, "ear_y": 0.012, "sweep": [0.55, 26, 24], "even": 30, "behind": 0.0, "widen": 0.075, "curtain": [50, 82, 0.050, 0.000, 20]}
if len(sys.argv) > 4: P.update(json.loads(sys.argv[4]) if sys.argv[4].startswith("{") else json.load(open(sys.argv[4])))
rng = np.random.default_rng(P["seed"]); K = 32; U = np.linspace(0, 1, K)
sm = lambda a, b, x: (lambda t: t * t * (3 - 2 * t))(np.clip((x - a) / (b - a), 0, 1))
unit = lambda a: a / np.maximum(np.linalg.norm(a, axis=-1, keepdims=True), 1e-9)
z = dict(np.load(WORK + "/" + IN + ".npz")); v = z["v"].astype("f8"); f = z["f"]; C = np.array([0, 0.015, -0.075])
tri = np.concatenate([f[:, :3], f[f[:, 3] >= 0][:, [0, 2, 3]]]); fn = np.cross(v[tri[:, 1]] - v[tri[:, 0]], v[tri[:, 2]] - v[tri[:, 0]]); vn = np.zeros_like(v)
for k in range(3): np.add.at(vn, tri[:, k], fn)
vn = unit(vn); out = z["a_inner"] < 0.1
ear = (np.abs(v[:, 0]) > 0.0715) & (v[:, 1] < 0.03) & (v[:, 1] > -0.09) & (v[:, 2] > -0.11) & (v[:, 2] < -0.02)
# skull radius on a longitude / latitude grid
ok = ~ear & (v[:, 1] > -0.05) & out; D = unit(v[ok] - C); RD = np.linalg.norm(v[ok] - C, axis=1); LO, LA = np.meshgrid(np.linspace(-np.pi, np.pi, 241), np.linspace(-np.pi / 2, np.pi / 2, 121), indexing="ij")
gd = np.stack([np.sin(LO) * np.cos(LA), np.sin(LA), np.cos(LO) * np.cos(LA)], -1); dd, ii = cKDTree(D).query(gd, k=24); w = np.exp(-(dd / np.maximum(0.06, dd[..., :1] * 1.2)) ** 2); SK = (RD[ii] * w).sum(-1) / w.sum(-1)


def skull(d): return map_coordinates(SK, [(np.arctan2(d[..., 0], d[..., 2]) + np.pi) / (2 * np.pi) * 240, (np.arcsin(np.clip(d[..., 1], -1, 1)) + np.pi / 2) / np.pi * 120], order=1)


def hairline(p):
    phi = np.degrees(np.arctan2(np.abs(p[:, 0]), p[:, 2] + 0.07))
    return np.interp(phi, [0, 18, 32, 44, 54, 62, 70, 80, 105, 118, 135, 180], [0.066, 0.065, 0.060, 0.049, 0.031, 0.008, -0.004, 0.016, 0.020, -0.03, -0.062, -0.0635]) + P["hairline_up"] * sm(66, 30, phi)


grid = np.linspace(-np.pi, np.pi, 181); az = lambda a: np.stack([np.sin(a), np.zeros_like(a), np.cos(a)], -1)
colr = np.max([skull(unit(az(grid) + [0, h, 0])) / np.sqrt(1 + h * h) for h in (-0.05, 0.05, 0.15)], 0)
ev = v[ear]; ea = np.arctan2(ev[:, 0], ev[:, 2] - C[2]); er = np.hypot(ev[:, 0], ev[:, 2] - C[2]); need = np.array([er[np.abs(ea - g) < 0.10].max(initial=0) for g in grid]); earb = gaussian_filter(np.maximum(need - colr, 0), 5, mode="wrap") * 1.05
colr = gaussian_filter(colr, 2, mode="wrap"); atz = lambda q, a: np.interp((a + np.pi) % (2 * np.pi) - np.pi, grid, q)
part = lambda zz: P["part_x"] + P["part_wave"] * np.sin(zz * 95 + 1.0) + 0.0008 * np.sin(zz * 260)
pline = lambda e: (lambda pz: unit(np.stack([part(pz), np.full(60, 0.09), pz - C[2]], 1)))(np.linspace(0.010, e, 60)); pd, pd2 = pline(-0.112), pline(P["part_end"])

# ---- roots: even over the scalp, thinning out at the hairline and along the parting
c = v[tri].mean(1); area = np.linalg.norm(fn, axis=1); jig = 0.0022 * np.sin(c[:, 0] * 420) + 0.0016 * np.sin(c[:, 0] * 1130 + c[:, 2] * 700); over = c[:, 1] - hairline(c) - jig
w = area * sm(-0.0015, 0.008, over) * ~((np.abs(c[:, 0]) > 0.0700) & (c[:, 1] < 0.022) & (c[:, 2] > -0.093)) * out[tri[:, 0]] * (1 + 2.6 * np.exp(-((c[:, 0] - part(c[:, 2])) / 0.007) ** 2) * (c[:, 1] > 0.05) + 0.9 * np.exp(-0.5 * (over / 0.012) ** 2) * (c[:, 1] > -0.02) + 1.5 * np.exp(-((c[:, 0] - P["part_x"]) / 0.016) ** 2) * np.exp(-0.5 * (over / 0.014) ** 2)); N = P["strands"]
if P.get("shell"): w = w * ~((c[:, 1] < 0.026) & (c[:, 2] > -0.075))  # roots before the ear would have to climb over it: sideburns take that place


def roots(n):
    t = rng.choice(len(tri), n, p=w / w.sum()); b = rng.dirichlet([1, 1, 1], n); return (v[tri[t]] * b[..., None]).sum(1)


def resample(p, k=K):
    s = np.concatenate([np.zeros((len(p), 1)), np.cumsum(np.linalg.norm(np.diff(p, axis=1), axis=2), 1)], 1); s = s / s[:, -1:] * 0.999999; m = p.shape[1]; o = np.arange(len(p))[:, None]
    q = (o + np.linspace(0, 1, k)[None] * 0.999998).ravel(); fl = (o + s).ravel(); return np.stack([np.interp(q, fl, p[..., i].ravel()) for i in range(3)], -1).reshape(len(p), k, 3)


def comb(r0, da, dend, dl, depth, tk=None):
    """Path of every root: r0 (n,3); da azimuth offset, dend length offset, dl lift factor, depth 0 (against the skull) .. 1 (top layer)."""
    n = len(r0); u0 = unit(r0 - C); j = np.argmax(u0 @ pd.T, 1); p = pd[j]
    if P["part_end"] != -0.112: j2 = np.argmax(u0 @ pd2.T, 1); w2 = sm(0.060, 0.085, r0[:, 1])[:, None]; p = unit(p * (1 - w2) + pd2[j2] * w2); j = np.where(w2[:, 0] > 0.5, j2, j)  # only the top fans out from the shorter parting; the sides would be dragged forwards
    g = u0 - p * (u0 * p).sum(1)[:, None]; near = np.linalg.norm(g, axis=1)
    side = np.where(r0[:, 0] > part(r0[:, 2]), 1.0, -1.0); lat = np.stack([side, 0 * side, np.full(n, -0.12)], 1); lt = unit(lat - p * (lat * p).sum(1)[:, None]); mixw = np.where((j > 0) & (j < 59), 0.45, 0.45 * sm(0.30, 0.0, near))[:, None]
    g = unit(unit(g + 1e-6 * lt) * (1 - mixw) + lt * mixw); h = unit(g - u0 * (g * u0).sum(1)[:, None])
    ang = np.arctan2(u0[:, 1], np.maximum(-h[:, 1], 1e-3)); ue = u0 * np.cos(ang)[:, None] + h * np.sin(ang)[:, None]; a = np.arctan2(ue[:, 0], ue[:, 2]); sg = np.where(np.abs(a) < 0.7, side, np.sign(a)); aa = np.abs(np.where(np.abs(a) < 0.7, 0.0, a))
    lim = np.radians(P["open"]); aa = lim + (np.pi - lim) * np.clip((aa - lim * 0.55) / (np.pi - lim * 0.55), 0, 1) ** P["squeeze"]  # squeezed, not clipped: no edge where hair piles up
    tk = np.zeros(n) if tk is None else tk; sq = np.clip((aa - lim) / (np.pi - lim), 0, 1) ** P["tuck_pow"]; ty = P["tuck_y"][::-1]; edge = lambda h: np.radians(np.interp(h, ty, P["tuck_deg"][::-1]))
    e0 = edge(P["tuck_y"][0]); aa = np.where(tk > 0, np.maximum(aa, e0 + (np.pi - e0) * sq), aa); press = tk * np.exp(-sq / 0.10)
    a = sg * (aa + da); ph = np.degrees(np.abs(a)); top = sm(0.02, 0.085, r0[:, 1]); front = sm(105, 60, ph)
    lift = (0.0012 + P["thick"] * depth + P["loft"] * (0.35 + 0.65 * top) * (0.25 + 0.75 * depth)) * dl
    zr = r0[:, 2]; vol = P["vol"] * sm(0.03, 0.075, r0[:, 1]) * np.maximum(sm(*P["vol_ramp"], np.abs(r0[:, 0] - part(zr))) * (P["vol_front"] + (1 - P["vol_front"]) * sm(0.02, -0.04, zr)), P["vol_back"] * sm(P["part_end"] + 0.03, P["part_end"] - 0.03, zr)) * (0.45 + 0.55 * depth) * dl
    dend = np.minimum(dend, P["short_max"])  # a lock cut too short would end in a tuft beside the eye
    dend = np.maximum(dend, -P["cut"]) if P["tuck"] else dend; end = P["end"] + (P["end_front"] - P["end"]) * front + P["layer"] * depth * top - 0.004 * sm(120, 170, ph) + dend
    ue = az(a); om = np.arccos(np.clip((u0 * ue).sum(1), -1, 1))[:, None, None]; t = np.linspace(0, 1, 26)[None, :, None]; dirs = (np.sin((1 - t) * om) * u0[:, None] + np.sin(t * om) * ue[:, None]) / np.sin(om)
    if P["tuck"]:  # hangs over the temple first, then runs back over the top of the ear
        el = np.arcsin(np.clip(dirs[..., 1], -1, 1)); la = np.arctan2(dirs[..., 0], dirs[..., 2]); tt = t[..., 0]; el = el - (np.radians(P["droop"]) * tk * (om[:, 0, 0] / 1.4) ** 2 * (0.75 + 0.5 * depth) * np.exp(-sq / 0.30))[:, None] * (tt ** 1.5 * (1 - tt) / 0.186)
        if P["over_ear"]: lo = np.interp(np.degrees(np.abs(la)), [35, 55, 72], [-0.30, -0.13, -0.015]) + (P["over_ear"] - 1) * (0.6 * depth + 0.4 * (1 - press))[:, None] * sm(40, 70, np.degrees(np.abs(la))) * sm(1.0, 0.8, tt); el = np.where(tk[:, None] > 0, 0.5 * (el + lo + np.sqrt((el - lo) ** 2 + 0.03 ** 2)), el)  # never below the top of the ear and up again: that kink reads as a tuft
        dirs = np.stack([np.sin(la) * np.cos(el), np.sin(el), np.cos(la) * np.cos(el)], -1)
    prof = P["lift0"] + (1 - P["lift0"]) * sm(0, P["rise"], t[..., 0]); dome = C + dirs * (skull(unit(dirs)) + 0.0004 + (lift[:, None] + vol[:, None] * (1 - (1 - P["vol_side"]) * sm(*P["vol_fade"], t[..., 0]))) * prof * (1 - P["press"] * press[:, None] * sm(0.55, 1.0, t[..., 0])))[..., None]
    if P["gravity"]:  # past the widest point of the head hair hangs down, it does not follow the skull inwards
        h = dome - C; hr = np.maximum(np.hypot(h[..., 0], h[..., 2]), 1e-6); gr = (P["gravity"] * (1 - press))[:, None]; k = 1 + gr * (np.maximum.accumulate(hr, 1) / hr - 1) * sm(0.35, 0.8, t[..., 0]); dome = C + np.stack([h[..., 0] * k, h[..., 1], h[..., 2] * k], -1)
    R = np.linalg.norm(dome[:, -1] - C, axis=1); y = C[1] + (end - C[1])[:, None] * np.linspace(0, 1, 24)[None, 1:]; drop = C[1] - y; q = drop / drop[:, -1:]
    aY = np.where(tk[:, None] > 0, np.sign(a)[:, None] * (edge(y) + (np.pi - edge(y)) * sq[:, None] + da[:, None]), a[:, None])
    base = np.maximum(atz(colr, aY), skull(ue)[:, None]) + lift[:, None] * (1 - P["press"] * press[:, None] * sm(0.10, 0.05, drop)); base = base + P["gravity"] * (1 - press[:, None]) * np.maximum(R[:, None] - base, 0); rr = R[:, None] + (base - R[:, None]) * sm(0, 0.03, drop) + P["flare"] * np.sin(aY) ** 2 * sm(0.03, 0.10, drop) + (atz(earb, a) * (1 - tk) * (0.35 + 0.65 * depth))[:, None] * sm(-0.004, 0.022, drop) * sm(0.125, 0.07, drop) - P["curl"] * (1.0 + 0.9 * sm(115, 165, ph))[:, None] * sm(0.025, 0.115, drop) ** 1.1 - 0.003 * front[:, None] * q
    fall = C + az(aY + np.sign(a)[:, None] * 0.045 * (front * (1 - tk))[:, None] * q) * rr[..., None]; fall[..., 1] = y; path = np.concatenate([dome, fall], 1)
    lowr = (u0[:, 1] < 0.10) & ((tk == 0) | (np.abs(np.arctan2(u0[:, 0], u0[:, 2])) > np.radians(100)))  # nape and sideburns hang straight down
    if lowr.any():
        r = r0[lowr]; al = np.arctan2(r[:, 0], r[:, 2] - C[2]); R0 = np.hypot(r[:, 0], r[:, 2] - C[2]); e = np.minimum(end[lowr] + 0.012 * depth[lowr], r[:, 1] - 0.014); t = np.linspace(0, 1, path.shape[1])[None]; y = r[:, 1:2] + (e - r[:, 1])[:, None] * t; dr = r[:, 1:2] - y
        al = al + (np.maximum(np.radians(P["open"] + 4), np.abs(al)) * np.sign(al) - al) * 1.0; rad = R0[:, None] + (0.0012 + 0.5 * lift[lowr])[:, None] * sm(0, 0.012, dr) - 0.25 * P["curl"] * t ** 2
        q = C + az(np.arctan2(r[:, 0], r[:, 2] - C[2])[:, None] + (al - np.arctan2(r[:, 0], r[:, 2] - C[2]))[:, None] * sm(0, 0.03, dr)) * rad[..., None]; q[..., 1] = y; path[lowr] = q
    path = resample(path)
    for _ in range(2): path[:, 1:-1] = 0.25 * path[:, :-2] + 0.5 * path[:, 1:-1] + 0.25 * path[:, 2:]
    path += (r0 - path[:, 0])[:, None] * (1 - sm(0, 0.12, U))[None, :, None]; return path


SH = json.load(open(P["shell"])) if P.get("shell") else None
if SH:  # outline of the hair as radii around C every 3 degrees: front view (0 = +x, 90 = up) and side views (0 = +z, 180 = back)
    def ring(q, lo, hi, flip=False):
        e = np.array([[180 - k[0] if flip else k[0], k[1]] for k in q if k[1] > 0.06]); e = e[np.argsort(e[:, 0])]; g = np.arange(lo, hi + 1.0); return gaussian_filter(np.interp(g, e[:, 0], e[:, 1]), 4, mode="nearest"), g
    W3 = {1: ring(SH["front"], -52, 90), -1: ring(SH["front"], -52, 90, True)}; ZF = ring([[a[0], 0.5 * (a[1] + b[1])] for a, b in zip(SH["left"], SH["right"])], 20, 90); ZB = ring([[a[0], max(a[1], b[1])] for a, b in zip(SH["left"], SH["right"])], -45, 90, True)

    def env(d):
        """outer radius of the hair in direction d: ellipse between the front, side and back outlines at the same height"""
        e = np.degrees(np.arcsin(np.clip(d[..., 1], -1, 1))); ph = np.arctan2(np.abs(d[..., 0]), d[..., 2]); x = np.where(d[..., 0] > 0, np.interp(e, W3[1][1], W3[1][0]), np.interp(e, W3[-1][1], W3[-1][0])); zz = np.where(d[..., 2] > 0, np.minimum(np.interp(e, ZF[1], ZF[0]), skull(d) + P["front_mm"] * 1e-3 * sm(80, 20, e) + 0.016 * sm(20, 80, e)), np.interp(e, ZB[1], ZB[0])); return (np.cos(ph) ** 2 / zz ** 2 + np.sin(ph) ** 2 / x ** 2) ** -0.5

    HY = np.linspace(-0.135, C[1], 60)  # below the centre the same outlines as half widths by height
    def wide(rg):
        q = rg[0] * np.cos(np.radians(rg[1])); y = C[1] + rg[0] * np.sin(np.radians(rg[1])); k = rg[1] <= 1; o = np.argsort(y[k]); return np.interp(HY, y[k][o], q[k][o])
    HX, HZ = {k: wide(W3[k]) for k in (1, -1)}, wide(ZB)


def comb_shell(r0, da, dend, dl, depth, tk):
    """Like comb, but one smooth curve per strand between the scalp and the outline of the hair: away from the parting, over the dome, behind the ear, straight down. tk 0: curtain strands from the front hairline that swing out over the temple."""
    n = len(r0); u0 = unit(r0 - C); j = np.argmax(u0 @ pd.T, 1); j2 = np.argmax(u0 @ pd2.T, 1); w2 = sm(0.060, 0.085, r0[:, 1])[:, None]; p = unit(pd[j] * (1 - w2) + pd2[j2] * w2); g = u0 - p * (u0 * p).sum(1)[:, None]
    side = np.where(r0[:, 0] > part(r0[:, 2]), 1.0, -1.0); lat = np.stack([side, 0 * side, np.full(n, -0.10)], 1); lt = unit(lat - u0 * (lat * u0).sum(1)[:, None]); g = unit(unit(g + 1e-6 * lt) * 0.5 + lt * 0.5); h = unit(g - u0 * (g * u0).sum(1)[:, None])
    ang = np.arctan2(u0[:, 1], np.maximum(-h[:, 1], 1e-3)); ue = u0 * np.cos(ang)[:, None] + h * np.sin(ang)[:, None]; aa = np.abs(np.arctan2(ue[:, 0], ue[:, 2])); az0 = np.abs(np.arctan2(u0[:, 0], u0[:, 2])); aa = np.maximum(aa, az0); lim = np.radians(P["open"]); sq = np.clip((aa - lim * 0.55) / (np.pi - lim * 0.55), 0, 1) ** P["tuck_pow"]
    ty = P["tuck_y"][::-1]; edge = lambda y: np.radians(np.interp(y, ty, P["tuck_deg"][::-1])); azy = lambda y: edge(y) + (np.pi - edge(y)) * sq[:, None]; press = np.exp(-sq / 0.10); cur = tk == 0
    y3 = P["ear_y"] - P["behind"] * sm(0.0, 0.5, sq); a3 = azy(np.full((n, 1), P["ear_y"]))[:, 0]; dirv = lambda a, e: np.stack([side * np.sin(a) * np.cos(e), np.sin(e) + 0 * a, np.cos(a) * np.cos(e)], 1); e3 = np.arcsin((y3 - C[1]) / 0.105)
    P3 = dirv(a3, e3); far3 = np.clip(np.linalg.norm(P3 - u0, axis=1) / 1.1, 0, 1); P1 = unit(u0 + h * (P["sweep"][0] * far3)[:, None]); P2 = dirv(a3 - np.radians(P["sweep"][1]) * np.exp(-sq / 0.45) * far3, e3 + np.radians(P["sweep"][2]) * far3)  # short ways get short handles, or they curl
    t = np.linspace(0, 1, 40)[None, :, None]; bz = lambda a, b, c_, d: (1 - t) ** 3 * a[:, None] + 3 * (1 - t) ** 2 * t * b[:, None] + 3 * (1 - t) * t * t * c_[:, None] + t ** 3 * d[:, None]; dirs = unit(bz(u0, P1, P2, P3)); tt = t[..., 0]
    inn = skull(dirs) + 0.0008; oute = np.maximum(env(dirs), inn + 0.002); f_ = (0.10 + 0.90 * depth)[:, None] * (1 - P["press"] * press[:, None] * sm(0.45, 0.95, tt)); rr = inn + (oute - inn) * f_ * sm(0, P["rise"], tt) * dl[:, None]; dome = C + dirs * rr[..., None]
    end = P["end"] + P["layer"] * (1 - depth) * 0.3 + np.maximum(dend, -P["cut"]) + (P["end_front"] - P["end"]) * press; y3 = y3[:, None]; y = y3 + (end[:, None] - y3) * np.linspace(0, 1, 26)[None, 1:]; aY = azy(y) + np.maximum(da, -0.3 * sq)[:, None] * sm(y3, y3 - 0.05, y); sx = side[:, None]
    hx = np.where(sx > 0, np.interp(y, HY, HX[1]), np.interp(y, HY, HX[-1])); hz = np.interp(y, HY, HZ); ro = (np.cos(aY) ** 2 / hz ** 2 + np.sin(aY) ** 2 / hx ** 2) ** -0.5; free = (0.62 + 0.38 * depth[:, None] ** 0.7); r3 = np.hypot(dome[:, -1, 0] - C[0], dome[:, -1, 2] - C[2])[:, None]
    q = sm(y3, y3 - P["widen"], y); rf = r3 + (ro * free * dl[:, None] ** 0.3 - r3) * q - P["curl"] * sm(-0.085, -0.135, y); fall = np.stack([sx * np.sin(aY) * rf, y, C[2] + np.cos(aY) * rf], -1); path = np.concatenate([dome, fall], 1)
    if cur.any():  # curtain: lifts off the forehead, lands on the temple, thin tips
        k = np.where(cur)[0]; m = len(k); rx = np.abs(r0[k, 0] - part(r0[k, 2])); far = np.clip(0.5 + 0.42 * np.sin(rx * 260 + side[k] * 1.3) + 0.35 * np.sin(rx * 97 + 2.0 * side[k]), 0, 1); ct = P["curtain"]; at = np.radians(ct[0] + (ct[1] - ct[0]) * far + np.degrees(da[k]) * 0.6); yt = ct[2] + (ct[3] - ct[2]) * far + 0.4 * dend[k]; et = np.arcsin(np.clip((yt - C[1]) / 0.10, -0.9, 0.9)); D3 = np.stack([side[k] * np.sin(at) * np.cos(et), np.sin(et), np.cos(at) * np.cos(et)], 1)
        U0 = u0[k]; fk = np.clip(np.linalg.norm(D3 - U0, axis=1) / 0.9, 0, 1); D1 = unit(U0 + (0.5 * fk)[:, None] * h[k]); e2 = et + 0.42 * fk; D2 = np.stack([side[k] * np.sin(at * 0.86) * np.cos(e2), np.sin(e2), np.cos(at * 0.86) * np.cos(e2)], 1); dv = unit((1 - t) ** 3 * U0[:, None] + 3 * (1 - t) ** 2 * t * D1[:, None] + 3 * (1 - t) * t * t * D2[:, None] + t ** 3 * D3[:, None]); lf = (0.35 + 0.65 * depth[k])[:, None] * ct[4] * 1e-3 * np.sin(np.pi * np.clip(tt, 0, 1) ** 0.75) ** 0.8 + 0.0015
        c_ = C + dv * (skull(dv) + lf)[..., None]; keep = 1 - P["curtain_rag"] * np.random.default_rng(P["seed"] + 7).uniform(0, 1, m) ** 1.5; q_ = tt[0][None] * keep[:, None] * (tt.shape[1] - 1); i0 = np.minimum(q_.astype(int), tt.shape[1] - 2); w_ = (q_ - i0)[..., None]; ii = np.arange(m)[:, None]; path[k] = resample(c_[ii, i0] * (1 - w_) + c_[ii, i0 + 1] * w_, path.shape[1])  # uneven tips
    lowr = (u0[:, 1] < 0.10) & (az0 > np.radians(100)) & ~cur
    if lowr.any():  # nape: straight down inside the rest
        r_ = r0[lowr]; al = np.arctan2(r_[:, 0], r_[:, 2] - C[2]); R0 = np.hypot(r_[:, 0], r_[:, 2] - C[2]); e = np.minimum(end[lowr] + 0.010, r_[:, 1] - 0.014); t1 = np.linspace(0, 1, path.shape[1])[None]; yy = r_[:, 1:2] + (e - r_[:, 1])[:, None] * t1; rad_ = R0[:, None] + (0.002 + 0.022 * depth[lowr])[:, None] * sm(0, 0.05, r_[:, 1:2] - yy); q = C + az(np.repeat(al[:, None], path.shape[1], 1)) * rad_[..., None]; q[..., 1] = yy; path[lowr] = q
    path = resample(path, 64)
    for _ in range(P["even"]): path[:, 1:-1] = 0.25 * path[:, :-2] + 0.5 * path[:, 1:-1] + 0.25 * path[:, 2:]
    path = resample(path); path += (r0 - path[:, 0])[:, None] * (1 - sm(0, 0.12, U))[None, :, None]; return path


if SH: comb = lambda r0, da, dend, dl, depth, tk=None: comb_shell(r0, da, dend, dl, depth, np.ones(len(r0)) if tk is None else tk)


def spread(p, n):
    """n points of p, far from each other."""
    p = p[: 12 * n]; pick = [0]; d = np.full(len(p), 9.0)
    for _ in range(n - 1): d = np.minimum(d, ((p - p[pick[-1]]) ** 2).sum(1)); pick.append(int(d.argmax()))
    return p[pick]


# ---- three levels: every strand follows its mid lock, every mid lock its large lock, a few follow nobody
root = roots(N); sidekey = lambda r: np.c_[r, 0.05 * (r[:, 0] > part(r[:, 2]))]; big = spread(roots(12 * P["large"]), P["large"]); mid = roots(P["mid"]); ib = cKDTree(sidekey(big)).query(sidekey(mid))[1]; im = cKDTree(sidekey(mid)).query(sidekey(root))[1]
nb, nm = len(big), len(mid); bA, bE, bL, bD = rng.normal(0, 0.030, nb), rng.normal(0, 0.0065, nb), rng.uniform(0.85, 1.18, nb), rng.beta(1.6, 1.3, nb)
mA, mE, mL, mD = bA[ib] + rng.normal(0, 0.022, nm), bE[ib] + rng.normal(0, 0.0065, nm), bL[ib] * rng.uniform(0.92, 1.08, nm), np.clip(bD[ib] + rng.normal(0, 0.20, nm), 0, 1)
tB = tM = tS = None
if P["tuck"]: tB = (rng.uniform(size=nb) > np.where(big[:, 0] > part(big[:, 2]), *P["loose"])) * 1.0; tM = np.where(rng.uniform(size=nm) < P["stray"], 0.0, tB[ib]); tS = np.where(rng.uniform(size=N) < 0.3 * P["stray"], 0.0, tM[im])
bE, mE = bE * P["rag"], mE * P["rag"]
fm = np.zeros(nm)
if max(P["frame"]):
    r2 = np.random.default_rng(P["seed"] + 1); edge_d = mid[:, 1] - hairline(mid); q = (edge_d < P.get("frame_deep", 0.012)) & (mid[:, 1] > 0.048) & (r2.uniform(size=nm) < np.where(mid[:, 0] > part(mid[:, 2]), *P["frame"])) if SH else (edge_d < 0.016) & (np.abs(mid[:, 0]) > 0.016) & (mid[:, 2] > -0.055) & (r2.uniform(size=nm) < np.where(mid[:, 0] > part(mid[:, 2]), *P["frame"]))
    fm = q * 1.0; mA = np.where(q, 0.35 * mA - P["frame_fwd"] * r2.uniform(0.3, 1.0, nm), mA); mE = np.where(q, mE * 0.5 + P["frame_up"] * r2.uniform(0, 1, nm) ** 1.5, mE); mD = np.where(q, 0.35 * mD, mD)
    if tM is not None: tM = np.where(q, 0.0, tM); tS = np.where(q[im], 0.0, tS)
    print("framing locks", int(q.sum()))
if P["lock_short"]: mE = mE + rng.exponential(P["lock_short"], nm)
PB = comb(big, bA, bE, bL, bD, tB); PM = comb(mid, mA, mE, mL, mD, tM); wav = lambda n, amp, fr: (amp * rng.normal(0, 1, (n, 1, 3)) * np.sin(U[None, :, None] * fr * rng.uniform(0.7, 1.3, (n, 1, 1)) + rng.uniform(0, 6.3, (n, 1, 3)))) * U[None, :, None]
PB += wav(nb, P["wave"], 6); PM += wav(nm, P["wave"] * 0.45, 9); PM += (PB[ib] - PM) * (P["pull_large"] * sm(0.10, 0.95, U))[None, :, None] * (1 - 0.92 * fm)[:, None, None]
fly = rng.uniform(size=N) < P["fly"]; path = comb(root, mA[im] + rng.normal(0, 0.012, N), mE[im] + rng.exponential(P["strand_short"], N) * P["rag"], mL[im] * np.where(fly, rng.uniform(1.0, 1.22, N), 1.0), np.clip(mD[im] + rng.normal(0, 0.16, N), 0, 1), tS)
off = path - PM[im]; tw = P["twist"] * rng.normal(0, 1, nm)[im][:, None] * U[None] ** 1.5; co, si = np.cos(tw), np.sin(tw); off = np.stack([off[..., 0] * co - off[..., 2] * si, off[..., 1], off[..., 0] * si + off[..., 2] * co], -1)
pull = np.clip(P["pull_mid"] * rng.uniform(0.75, 1.15, N) * rng.uniform(0.75, 1.1, nm)[im], 0, 0.96) * np.where(fly, 0.25, 1); path = PM[im] + off * (1 - pull[:, None] * sm(0.06, 0.85, U)[None])[..., None]
path += (root - path[:, 0])[:, None] * (1 - sm(0, 0.12, U))[None, :, None] + wav(N, 0.00028, 11) + wav(N, 0.0011, 8) * fly[:, None, None]
if P["tip_drift"]:  # the last centimetres of every lock lean a little to one side and in or out: pointed, open ends
    q = path - C; dr = (P["tip_drift"] * rng.normal(0, 1, nm))[im][:, None] * sm(0.62, 1.0, U)[None]; co, si = np.cos(dr), np.sin(dr); sc = 1 + (0.06 * rng.normal(-0.25, 1, nm))[im][:, None] * sm(0.60, 1.0, U)[None]; path = C + np.stack([(q[..., 0] * co + q[..., 2] * si) * sc, q[..., 1], (q[..., 2] * co - q[..., 0] * si) * sc], -1)
rad = P["radius_um"] * 1e-6 * rng.uniform(0.75, 1.15, N) * np.where(fly, 0.7, 1); G = [path]; GR = [rad[:, None] * (1 - (1 - P["tip"]) * sm(0.55, 1.0, U)[None])]

# ---- forehead wisps and baby hair
fr = np.where((v[:, 2] > -0.06) & out)[0]; ft = cKDTree(v[fr][:, :2]); skin = lambda x, y: v[fr[ft.query(np.stack(np.broadcast_arrays(x, y), -1))[1]]]; px = P["part_x"]
if P["wisps"]:  # x root, back from the hairline, x tip, y tip, distance from the skin, width (mm), strands
    W = P.get("wisp") or [[-2, 3, -11, 23, 3, 4.5, 46], [-3, 4, -17, 27, 4, 4.0, 22], [-7, 5, -30, 27, 4, 7, 40], [-12, 5, -38, 26, 4, 7, 44], [-17, 5, -44, 25, 4, 8, 60], [-20, 6, -49, 24, 5, 8, 70], [4, 5, 24, 31, 5, 5, 20], [9, 5, 41, 28, 5, 7, 34], [16, 5, 48, 25, 5, 8, 54]]
    for x0, back, x1, y1, o, wd, n in W:
        n = int(n * P["wisp_n"]); u = rng.normal(0, 1, (n, 2)); tight = rng.uniform(0.25, 0.9, n); xr = px + (x0 + wd * 0.45 * u[:, 0]) * 1e-3; yr = hairline(np.c_[xr, 0 * xr, 0 * xr + 0.005]) + (back + 1.5 * u[:, 1]) * 1e-3; r0 = skin(xr, yr); xt = (x1 + wd * 0.30 * u[:, 0] * tight + rng.normal(0, 0.8, n)) * 1e-3; yt = (y1 + rng.exponential(5, n)) * 1e-3
        e = np.stack([xt, yt, skin(xt, yt)[:, 2] + o * 1e-3 * (0.6 + 0.4 * tight)], 1); n0 = unit(r0 - C); s = np.sign(x1); xm, ym = xr + (xt - xr) * 0.72, yr * 0.55 + yt * 0.45; m = np.stack([xm, ym, skin(xm, ym)[:, 2] + (o + 2.2) * 1e-3], 1); a = r0 + n0 * 0.007 + np.array([s * 0.002, 0.001, 0.004]) * (0.8 + 0.4 * tight[:, None]); t = U[None, :, None]
        G.append(((1 - t) ** 3 * r0[:, None] + 3 * (1 - t) ** 2 * t * a[:, None] + 3 * (1 - t) * t * t * m[:, None] + t ** 3 * e[:, None]) + wav(n, 0.0003, 9)); GR.append(P["radius_um"] * 1e-6 * rng.uniform(0.75, 1.1, n)[:, None] * (1 - 0.85 * U[None] ** 1.5))
nbh = P["baby"]; q = (c[:, 2] > -0.075) & (np.abs(over) < 0.006) & (np.abs(c[:, 0]) < 0.071) & (c[:, 1] > 0.004); wq = area * q; t = rng.choice(len(tri), nbh, p=wq / wq.sum()); r0 = (v[tri[t]] * rng.dirichlet([1, 1, 1], nbh)[..., None]).sum(1); nn = unit(fn[t])
dr = unit(np.stack([np.sign(r0[:, 0] - px) * (0.35 + 0.7 * rng.uniform(size=nbh)), rng.normal(0.25, 0.45, nbh) - 0.9 * sm(0.045, 0.02, r0[:, 1]), -0.55 + rng.normal(0, 0.3, nbh)], 1)); dr = unit(dr - nn * (dr * nn).sum(1)[:, None]); ln = rng.uniform(0.004, 0.014, nbh)[:, None, None]; s = U[None, :, None]
G.append(r0[:, None] + ln * (dr[:, None] * s + nn[:, None] * (0.35 * s - 0.28 * s * s) + rng.normal(0, 0.16, (nbh, 1, 3)) * s * s)); GR.append(rng.uniform(9e-6, 20e-6, nbh)[:, None] * (1 - 0.85 * U[None]))
if P["crown"]:  # a few short hairs stand up along the parting and over the crown
    n = P["crown"]; r0 = roots(12 * n); r0 = r0[r0[:, 1] > 0.078][:n]; n = len(r0); up = unit(r0 - C); s = np.sign(r0[:, 0] - px); t = U[None, :, None]; ln = rng.uniform(0.012, 0.034, n)[:, None, None]
    d0 = unit(up + rng.normal(0, 0.35, (n, 3)) + np.stack([0.4 * s, 0 * s, 0 * s], 1)); d1 = unit(np.stack([s, 0.1 + 0 * s, rng.normal(-0.2, 0.6, n)], 1)); G.append(r0[:, None] + ln * (d0[:, None] * (t - 0.35 * t * t) + d1[:, None] * 0.75 * t ** 2) + wav(n, 0.0006, 7)); GR.append(rng.uniform(13e-6, 24e-6, n)[:, None] * (1 - 0.8 * U[None]))
if P["burn"]:  # loose hair before the ear: short and fine, plus two or three long ones
    n = P["burn"]; s = np.where(rng.uniform(size=n) < 0.5, 1.0, -1.0); yr = rng.uniform(-0.002, 0.024, n); zr = -0.036 - 0.45 * (0.024 - yr) + rng.normal(0, 0.0035, n); sd = {q: np.where((v[:, 0] * q > 0.03) & out & ~ear)[0] for q in (1, -1)}; tr = {q: cKDTree(v[i][:, 1:]) for q, i in sd.items()}
    on = lambda y, d, o: np.stack([np.where(s > 0, v[sd[1]][tr[1].query(np.c_[y, d])[1], 0] + o, v[sd[-1]][tr[-1].query(np.c_[y, d])[1], 0] - o), y, d], 1); lng = rng.uniform(size=n) < 0.10; L0 = np.where(lng, rng.uniform(0.055, 0.105, n), rng.uniform(0.010, 0.034, n))
    p0, p2 = on(yr, zr, 0.0), on(yr - L0, zr - 0.10 * L0 + rng.normal(0, 0.07, n) * L0, np.where(lng, 0.003, 0.0012)); p1 = 0.5 * (p0 + p2); p1[:, 0] += s * np.where(lng, 0.007, 0.0025); p1[:, 2] += 0.12 * L0; t = U[None, :, None]
    G.append((1 - t) ** 2 * p0[:, None] + 2 * t * (1 - t) * p1[:, None] + t * t * p2[:, None] + wav(n, 0.0004, 7)); GR.append(np.where(lng, 36e-6, rng.uniform(16e-6, 32e-6, n))[:, None] * (1 - 0.85 * U[None]))
if P["sideburn"]:  # small pointed tufts under the edge of the hair before the ear, down and a little back
    for s in (1, -1):
        i = np.where((v[:, 0] * s > 0.03) & out & ~ear)[0]; tr = cKDTree(v[i][:, 1:]); on = lambda y, d, o: np.stack([v[i[tr.query(np.c_[y, d])[1]], 0] + s * o, y, d], 1)
        for k in range(P["sideburn"]):
            n = int(rng.integers(5, 16)); far = k % 7 == 0; c0 = np.array([rng.uniform(0.004, 0.020), 0.0]); c0[1] = -0.031 - 0.75 * (0.020 - c0[0]) + rng.normal(0, 0.003); L0 = rng.uniform(0.050, 0.085) if far else rng.uniform(0.012, 0.030); sl = rng.uniform(-0.10, 0.45); u = rng.normal(0, 1, (n, 2)); ln = L0 * rng.uniform(0.6, 1.05, n)
            y0, d0 = c0[0] + 0.0022 * u[:, 0], c0[1] + 0.0022 * u[:, 1]; y1, d1 = y0 - ln, d0 - sl * ln * 0.8 - 0.0014 * u[:, 1] + rng.normal(0, 0.0012, n); p0, p2 = on(y0, d0, 0.0), on(y1, d1, 0.0035 if far else 0.0012); pm = 0.5 * (p0 + p2); pm[:, 0] += s * (0.006 if far else 0.0025); pm[:, 2] += 0.16 * ln; t = U[None, :, None]
            G.append((1 - t) ** 2 * p0[:, None] + 2 * t * (1 - t) * pm[:, None] + t * t * p2[:, None] + wav(n, 0.0004, 6)); GR.append(rng.uniform(18e-6, 34e-6, n)[:, None] * (1 - 0.85 * U[None]))
g, r = np.concatenate(G), np.concatenate(GR)

# ---- nothing inside the head, nothing in front of the eyes
if P["ear_clean"]:  # pushed off the ear, strands curl up into a tuft: they are left out, and the ear pushes nothing
    d = cKDTree(v[ear & out]).query(g.reshape(-1, 3), distance_upper_bound=0.004, workers=-1)[0].reshape(g.shape[:2]); a = np.degrees(np.arctan2(np.abs(g[..., 0]), g[..., 2] - C[2])); long = np.linalg.norm(g[:, -1] - g[:, 0], axis=1) > 0.04
    k = ~(((d < 0.0016) & (a < 97)).any(1) & (np.abs(g[:, 0, 0]) < 0.0705) & long); print("off the ear", int((~k).sum())); g, r = g[k], r[k]; out = out & ~ear
T = cKDTree(v[out]); vo, no = v[out], vn[out]
for _ in range(2):
    d, i = T.query(g.reshape(-1, 3), workers=-1); q = g.reshape(-1, 3); dp = ((q - vo[i]) * no[i]).sum(1); m = np.where((d < 0.02) & (dp < 0.0006), 0.0006 - dp, 0).reshape(g.shape[:2]); m[:, 0] = 0; m = gaussian_filter(m, (0, 2.0)) * 1.3 if P["tuck"] else m; m = m * sm(0, 0.10, U)[None]; g = g + (m[..., None] * no[i].reshape(g.shape))
ph = np.degrees(np.arctan2(np.abs(g[..., 0]), g[..., 2] - C[2])); bad = (g[..., 1] < P["clear_y"]) & (ph < P["clear_deg"]) & (g[..., 1] > -0.045); n0 = len(g); keep = ~bad.any(1); g, r = g[keep], r[keep]
eye = z["eye"]; hidden = ((np.abs(g[..., 1] - eye[0][1]) < 0.012) & (g[..., 2] > eye[0][2])).any(1)
near = np.abs(g[:, 0, 0] - part(g[:, 0, 2])) / (P["dull_mm"] * 1e-3); dull = np.clip(1 - near, 0, 1)[:, None] * sm(0.75, 0.10, U)[None]; dull = np.maximum(dull, 0.8 * sm(0.10, 0.0, U)[None]); dull = np.clip(dull * P.get("dull", 1.0), 0, 1)
so = v[:, 1] - hairline(v); z["a_scalp"] = (sm(-0.002, 0.010, so) * (1 - P["part_light"] * np.exp(-((v[:, 0] - part(v[:, 2])) / 0.0016) ** 2) * (v[:, 1] > 0.05)) * ~ear * (v[:, 1] > -0.075)).astype("f4")  # shade between the roots, the parting line itself stays lighter
q = z["fuzz"][:, 0]; k = (q[:, 1] < hairline(q) - 0.002) & ((np.degrees(np.arctan2(np.abs(q[:, 0]), q[:, 2] - C[2])) < P["open"] + 8) | (q[:, 1] < -0.03)); z["fuzz"], z["fuzz_r"] = z["fuzz"][k], z["fuzz_r"][k]  # no peach fuzz under the hair, it glitters there
if P["tuck"]: nn = cKDTree(g[:, 2::3].reshape(-1, 3)).query(v, k=60, distance_upper_bound=0.012, workers=-1)[0]; z["a_cover"] = np.isfinite(nn).mean(1).astype("f4")  # skin with hair right above it: no gloss there
z["groom"], z["groom_r"], z["groom_dull"] = g.astype("f4"), r.astype("f4"), dull.astype("f4"); np.savez(WORK + "/" + OUT + ".npz", **z)
print(OUT, len(g), "strands, removed in front of the face", n0 - len(g), "| beside the eye in profile", int(hidden.sum()), "| z max %.1f y min %.1f half width %.1f mm" % (g[..., 2].max() * 1e3, g[..., 1].min() * 1e3, np.abs(g[..., 0]).max() * 1e3))
