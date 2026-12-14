# Path B scene generator: path A's layout (heightmap, splat / foliage masks, cabin mesh.generate
# recipes, scene skeleton) with path B's generated assets: card-based trees / ferns / shrubs
# (veg_gen.py) and 1024^2 surface textures (tex_b.py). Pure numpy + Pillow, deterministic. Run:
#   python gen_assets.py            (writes next to this script's parent: scene_b/)
import json
import math
import os

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEX = os.path.join(ROOT, "textures")
TER = os.path.join(ROOT, "terrain")
REC = os.path.join(ROOT, "recipes")
for d in (TEX, TER, REC):
    os.makedirs(d, exist_ok=True)

# ---------------------------------------------------------------- terrain layout (world meters)
HM_N = 1025           # heightmap samples per side
SPACING = 2.0         # m per heightmap sample -> 2048 m terrain
FINE_N = 2049         # splat / mask / authoring grid (1 m)
ORIGIN = (-1024.0, -1500.0)
H_OFFSET = -12.0
H_SCALE = 700.0
WATER_Y = 0.35
CABIN = (6.0, -2.0)   # cabin center (x, z)
START = (-7.0, 16.0)  # player start
LAKE = (-60.0, -230.0, 230.0, 200.0)  # center x, z, radius x, radius z


def fbm_periodic(n, beta, seed, lo=1.0):
    """Tileable fractal noise in [0, 1] (FFT-filtered white noise, 1/f^beta)."""
    rng = np.random.default_rng(seed)
    f = np.fft.fftfreq(n)[:, None] ** 2 + np.fft.fftfreq(n)[None, :] ** 2
    f = np.sqrt(f) * n
    amp = np.where(f < lo, 0.0, 1.0 / np.maximum(f, 1.0) ** beta)
    spec = np.fft.fft2(rng.standard_normal((n, n))) * amp
    out = np.real(np.fft.ifft2(spec))
    out -= out.min()
    return out / max(out.max(), 1e-9)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def seg_dist(px, pz, a, b):
    ax, az = a
    bx, bz = b
    dx, dz = bx - ax, bz - az
    t = np.clip(((px - ax) * dx + (pz - az) * dz) / (dx * dx + dz * dz), 0, 1)
    return np.hypot(px - (ax + t * dx), pz - (az + t * dz))


PATH = [START, (-2.0, 6.0), (0.5, 1.5), (-6.0, -10.0), (-16.0, -22.0)]


def build_terrain():
    n = FINE_N
    xs = ORIGIN[0] + np.arange(n)
    zs = ORIGIN[1] + np.arange(n)
    X, Z = np.meshgrid(xs, zs)  # row = z, col = x (1 m grid)
    lowf = fbm_periodic(n, 2.2, 11, lo=6.0)
    midf = fbm_periodic(n, 1.6, 12, lo=40.0)
    h = 2.2 + 3.0 * (lowf - 0.5) + 0.6 * (midf - 0.5)
    # lake basin (north of the cabin, ~25 m away)
    lx, lz, rx, rz = LAKE
    warp = fbm_periodic(n, 2.0, 13, lo=8.0) - 0.5
    ld = np.sqrt(((X - lx) / rx) ** 2 + ((Z - lz) / rz) ** 2) + 0.12 * warp * smoothstep(-60.0, -200.0, Z)
    inside = 1.0 - smoothstep(0.93, 1.05, ld)
    h = h * (1.0 - inside) + np.clip(-9.0 + 9.0 * ld, -9.0, 0.6) * inside
    # mountain range beyond the lake (north, -z), side ridges, hills behind the start
    ridge = 1.0 - np.abs(2.0 * fbm_periodic(n, 1.9, 14, lo=5.0) - 1.0)
    ridge2 = fbm_periodic(n, 1.7, 15, lo=12.0)
    north = smoothstep(-430.0, -1050.0, Z)
    h += north * (210.0 + 260.0 * ridge + 50.0 * ridge2)
    side = smoothstep(330.0, 720.0, np.abs(X + 60.0)) * (90.0 + 220.0 * ridge)
    south = smoothstep(120.0, 480.0, Z) * (50.0 + 110.0 * ridge)
    h += np.maximum(side, south) * (1.0 - north)
    # cabin pad and path: flatten / slightly sink
    pad = 1.0 - smoothstep(7.0, 14.0, np.hypot(X - CABIN[0], Z - CABIN[1]))
    h = h * (1 - pad) + 2.3 * pad
    pd = np.full_like(X, 1e9)
    for a, b in zip(PATH[:-1], PATH[1:]):
        pd = np.minimum(pd, seg_dist(X, Z, a, b))
    h -= 0.08 * (1.0 - smoothstep(0.8, 1.6, pd))
    hf = h
    h = hf[::2, ::2]
    norm = np.clip((h - H_OFFSET) / H_SCALE, 0.0, 1.0)
    (norm * 65535.0 + 0.5).astype("<u2").tofile(os.path.join(TER, "height.r16"))
    hq2 = H_OFFSET + H_SCALE * np.round(norm * 65535.0) / 65535.0
    hq = hf

    # splat: R forest floor, G gravel path, B rock (also cliff layer), A shore mud
    gy, gx = np.gradient(hq, 1.0)
    slope = np.hypot(gx, gy)
    path_w = 1.0 - smoothstep(0.7, 1.5, pd + 0.6 * (midf - 0.5))
    pad_w = (1.0 - smoothstep(3.2, 4.6, np.hypot(X - CABIN[0], Z - CABIN[1]))) * 0.7
    gravel = np.clip(np.maximum(path_w, pad_w), 0, 1)
    shore = (1.0 - smoothstep(0.2, 1.6, hq - WATER_Y)) * (1 - gravel)
    rock = np.clip(smoothstep(2.0, 2.8, slope + 0.3 * (midf - 0.5)) + smoothstep(620.0, 700.0, hq), 0, 1) * (1 - gravel)
    floor = np.clip(1.0 - gravel - shore - rock, 0, 1)
    s = np.stack([floor, gravel, rock, shore], -1)
    s /= np.maximum(s.sum(-1, keepdims=True), 1e-6)
    Image.fromarray((s * 255 + 0.5).astype(np.uint8), "RGBA").save(os.path.join(TER, "splat.png"))
    # foliage masks: R trees (forest floor away from cabin/path/shore), G undergrowth
    clear = smoothstep(8.0, 12.0, np.hypot(X - CABIN[0], Z - CABIN[1])) * smoothstep(2.0, 4.5, pd)
    view = (1.0 - smoothstep(0.0, 4.0, X - 2.0)) * (1.0 - smoothstep(0.0, 4.0, -32.0 - X)) * (1.0 - smoothstep(0.0, 4.0, Z - 6.0))
    clear = clear * (1.0 - view)
    trees = floor * clear * smoothstep(1.0, 2.2, hq - WATER_Y) * (1.0 - smoothstep(600.0, 680.0, hq))
    dcab = np.hypot(X - CABIN[0], Z - CABIN[1])
    under = floor * smoothstep(4.2, 5.5, dcab) * smoothstep(0.9, 1.6, pd) * (1.0 - smoothstep(110.0, 150.0, dcab))
    m = np.zeros((n, n, 4), np.uint8)
    m[..., 0] = (np.clip(trees, 0, 1) * 255).astype(np.uint8)
    m[..., 1] = (np.clip(under, 0, 1) * 255).astype(np.uint8)
    m[..., 3] = 255
    Image.fromarray(m, "RGBA").save(os.path.join(TER, "foliage_mask.png"))
    # macro color (far distance) from the splat mix
    cols = np.array([[0.045, 0.07, 0.03], [0.20, 0.19, 0.18], [0.12, 0.12, 0.11], [0.12, 0.10, 0.08]])
    macro = (s @ cols) * (0.85 + 0.3 * lowf[..., None])
    macro = np.clip(macro, 0, 1) ** (1 / 2.2)
    Image.fromarray((macro * 255).astype(np.uint8), "RGB").convert("RGBA").save(os.path.join(TER, "macro.png"))

    def height_at(x, z):
        c = (x - ORIGIN[0]) / SPACING
        r = (z - ORIGIN[1]) / SPACING
        hq = hq2
        c0, r0 = int(math.floor(c)), int(math.floor(r))
        fc, fr = c - c0, r - r0
        a, b = hq[r0, c0], hq[r0, c0 + 1]
        cc, d = hq[r0 + 1, c0], hq[r0 + 1, c0 + 1]
        return (a * (1 - fc) + b * fc) * (1 - fr) + (cc * (1 - fc) + d * fc) * fr

    return height_at


# ---------------------------------------------------------------- textures
def normal_from_height(h, strength):
    gy, gx = np.gradient(h)
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5
    nx, ny, nz = -gx * strength, gy * strength, np.ones_like(h)  # +Y green = image up
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    rgb = np.stack([nx / ln, ny / ln, nz / ln], -1) * 0.5 + 0.5
    return (rgb * 255 + 0.5).astype(np.uint8)


def save_set(name, albedo_lin, height, rough, ao=None, metal=0.0, nstrength=6.0):
    srgb = np.clip(albedo_lin, 0, 1) ** (1 / 2.2)
    Image.fromarray((srgb * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(TEX, f"{name}_albedo.png"))
    Image.fromarray(normal_from_height(height, nstrength), "RGB").save(os.path.join(TEX, f"{name}_normal.png"))
    ao = np.ones_like(height) if ao is None else ao
    orm = np.stack([ao, np.clip(rough, 0, 1), np.full_like(height, metal)], -1)
    Image.fromarray((orm * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(TEX, f"{name}_orm.png"))
    Image.fromarray((np.clip(height, 0, 1) * 255).astype(np.uint8), "L").save(os.path.join(TEX, f"{name}_height.png"))


def mix(a, b, t):
    return np.asarray(a)[None, None, :] * (1 - t[..., None]) + np.asarray(b)[None, None, :] * t[..., None]


def pebbles(n, count, rmin, rmax, seed):
    rng = np.random.default_rng(seed)
    h = np.zeros((n, n))
    col = np.zeros((n, n))
    yy, xx = np.mgrid[0:n, 0:n]
    for _ in range(count):
        cx, cy = rng.uniform(0, n, 2)
        r = rng.uniform(rmin, rmax)
        rr = int(math.ceil(r)) + 1
        ix = (np.arange(int(cx) - rr, int(cx) + rr + 1)) % n
        iy = (np.arange(int(cy) - rr, int(cy) + rr + 1)) % n
        dx = (np.arange(int(cx) - rr, int(cx) + rr + 1) - cx)[None, :]
        dy = (np.arange(int(cy) - rr, int(cy) + rr + 1) - cy)[:, None]
        d = np.sqrt(dx * dx + dy * dy) / r
        dome = np.sqrt(np.clip(1 - d * d, 0, 1)) * r / rmax
        sub = h[np.ix_(iy, ix)]
        upd = dome > sub
        sub[upd] = dome[upd]
        h[np.ix_(iy, ix)] = sub
        c = col[np.ix_(iy, ix)]
        c[upd] = rng.uniform(0.0, 1.0)
        col[np.ix_(iy, ix)] = c
    return h, col


def build_textures():
    n = 512
    # forest floor: needles, moss patches, dirt
    f1, f2, f3 = fbm_periodic(n, 1.4, 21, lo=3), fbm_periodic(n, 0.9, 22, lo=20), fbm_periodic(n, 2.0, 23, lo=2)
    moss = smoothstep(0.45, 0.65, f3)
    alb = mix([0.075, 0.050, 0.030], [0.055, 0.075, 0.022], moss) * (0.7 + 0.6 * f2[..., None])
    alb = alb * (0.85 + 0.3 * f1[..., None])
    save_set("forest_floor", alb, 0.6 * f1 + 0.4 * f2, 0.85 + 0.1 * f2, ao=0.75 + 0.25 * f1, nstrength=10)
    # gravel
    ph, pc = pebbles(n, 2600, 3.0, 9.0, 31)
    g = fbm_periodic(n, 1.2, 32, lo=8)
    base = mix([0.20, 0.19, 0.17], [0.36, 0.34, 0.31], pc) * (0.8 + 0.4 * g[..., None])
    dirt = np.array([0.12, 0.10, 0.08])[None, None, :]
    alb = np.where((ph > 0.02)[..., None], base, dirt * (0.8 + 0.4 * g[..., None]))
    save_set("gravel", alb, ph * 0.9 + 0.1 * g, 0.75 + 0.2 * (1 - ph), ao=0.55 + 0.45 * np.clip(ph * 2, 0, 1), nstrength=14)
    # rock
    r1, r2 = fbm_periodic(n, 1.7, 41, lo=2), fbm_periodic(n, 1.0, 42, lo=10)
    rid = 1.0 - np.abs(2 * r1 - 1)
    alb = mix([0.075, 0.08, 0.065], [0.15, 0.145, 0.13], r2) * (0.75 + 0.35 * rid[..., None])
    save_set("rock", alb, 0.7 * rid + 0.3 * r2, 0.8 + 0.15 * r2, ao=0.6 + 0.4 * rid, nstrength=12)
    # shore mud (wet)
    m1, m2 = fbm_periodic(n, 1.5, 51, lo=3), fbm_periodic(n, 0.9, 52, lo=16)
    alb = mix([0.07, 0.06, 0.045], [0.13, 0.11, 0.08], m1) * (0.85 + 0.3 * m2[..., None])
    save_set("mud", alb, 0.5 * m1 + 0.5 * m2, 0.45 + 0.3 * m2, nstrength=6)
    # wood planks (horizontal boards, 8 per tile, painted dark brown stain)
    yy, xx = np.mgrid[0:n, 0:n] / n
    board = np.floor(yy * 8)
    rng = np.random.default_rng(61)
    tone = rng.uniform(0.8, 1.15, 8)[board.astype(int)]
    grain = fbm_periodic(n, 1.2, 62, lo=4)
    grain = np.roll(grain, 0, 1)
    streak = 0.5 + 0.5 * np.sin((yy * 8 * 40) + 12 * grain)
    v = (yy * 8) % 1.0
    groove = smoothstep(0.0, 0.05, v) * smoothstep(1.0, 0.93, v)
    alb = np.array([0.105, 0.060, 0.035])[None, None, :] * (tone * (0.85 + 0.2 * streak) * (0.45 + 0.55 * groove))[..., None]
    save_set("wood_planks", alb, 0.7 * groove + 0.1 * streak, 0.7 + 0.15 * grain, ao=0.5 + 0.5 * groove, nstrength=8)
    # standing-seam metal roof (seams along V, 6 per tile), slight rust/dirt streaks
    u = (xx * 6) % 1.0
    seam = np.exp(-((u - 0.5) ** 2) / 0.0008)
    dirtn = fbm_periodic(n, 1.3, 71, lo=3)
    alb = mix([0.085, 0.085, 0.09], [0.11, 0.085, 0.07], smoothstep(0.55, 0.8, dirtn))
    save_set("metal_roof", alb, 0.8 * seam + 0.05 * dirtn, 0.4 + 0.3 * dirtn, metal=0.7, nstrength=10)
    # bark
    b1 = fbm_periodic(n, 1.1, 81, lo=4)
    bx = np.roll(b1, 0, 0)
    ridges = 0.5 + 0.5 * np.sin(xx * 2 * math.pi * 14 + 6 * b1)
    alb = np.array([0.09, 0.065, 0.05])[None, None, :] * (0.6 + 0.6 * ridges[..., None])
    save_set("bark", alb, ridges * 0.8 + 0.2 * bx, 0.9 + 0 * bx, ao=0.6 + 0.4 * ridges, nstrength=10)


# ---------------------------------------------------------------- mesh.generate recipes
def box(size, at=(0, 0, 0), rot=None):
    node = {"op": "box", "size": list(size)}
    if rot:
        node = {"op": "rotate", "degrees": list(rot), "children": [node]}
    return {"op": "translate", "offset": list(at), "children": [node]}


def build_recipes():
    W, D, H = 7.2, 4.8, 2.6  # cabin footprint x, z and wall height (cabin local, floor at y=0.45)
    fl = 0.45
    walls = {"op": "difference", "children": [
        box((W, H, D), (0, fl + H / 2, 0)),
        box((W - 0.3, H, D - 0.3), (0, fl + H / 2 + 0.15, 0)),
        box((0.9, 2.0, 0.6), (-2.2, fl + 1.0, D / 2)),        # door (+z side)
        box((1.1, 0.9, 0.6), (0.8, fl + 1.55, D / 2)),        # window front
        box((0.9, 0.9, 0.6), (W / 2, fl + 1.55, 0.4)),        # window gable side
    ]}
    pitch = 22.0
    half = D / 2 + 0.45
    slab_len = half / math.cos(math.radians(pitch))
    rise = math.tan(math.radians(pitch)) * (D / 2)
    roof = {"op": "union", "children": [
        box((W + 0.9, 0.08, slab_len), (0, fl + H + rise / 2 + 0.05, -half / 2), (-pitch, 0, 0)),
        box((W + 0.9, 0.08, slab_len), (0, fl + H + rise / 2 + 0.05, half / 2), (pitch, 0, 0)),
    ]}
    gable = {"op": "union", "children": [
        {"op": "translate", "offset": [sx * (W / 2 - 0.08), fl + H, 0], "children": [
            {"op": "rotate", "degrees": [0, 90, 0], "children": [
                {"op": "scale", "factor": [D / 2, rise, 0.14], "children": [
                    {"op": "cylinder", "radius": 1.0, "height": 1.0, "radius_top": 0.0, "segments": 3,
                     "center": False}]}]}]} for sx in (-1, 1)]}
    # simple triangular gables approximated by thin prisms (3-segment cones scaled)
    mats = {
        "wood": {"base_color": [1, 1, 1, 1], "roughness": 0.8},
        "roof": {"base_color": [1, 1, 1, 1], "metallic": 0.7, "roughness": 0.45},
        "trim": {"base_color": [0.08, 0.06, 0.045, 1], "roughness": 0.85},
        "glass": {"base_color": [0.02, 0.025, 0.03, 1], "metallic": 0.0, "roughness": 0.08,
                  "emissive": [0.0, 0.0, 0.0]},
        "stone": {"base_color": [0.22, 0.21, 0.2, 1], "roughness": 0.9},
        "chimney": {"base_color": [0.05, 0.05, 0.05, 1], "metallic": 0.8, "roughness": 0.5},
    }
    groups = {
        "cabin_wood": [{"name": "walls", "material": "wood", "shape": walls},
                       {"name": "gables", "material": "wood", "shape": gable}],
        "cabin_roof": [{"name": "roof", "material": "roof", "shape": roof}],
        "cabin_trim": [
            {"name": "floor", "material": "trim", "shape": box((W, 0.2, D), (0, fl - 0.1, 0))},
            {"name": "piers", "material": "stone", "shape": {"op": "union", "children": [
                box((0.35, fl + 0.4, 0.35), (sx * (W / 2 - 0.3), fl / 2 - 0.4, sz * (D / 2 - 0.3)))
                for sx in (-1, 1) for sz in (-1, 1)]}},
            {"name": "window_glass", "material": "glass", "shape": {"op": "union", "children": [
                box((1.1, 0.9, 0.04), (0.8, fl + 1.55, D / 2 - 0.12)),
                box((0.04, 0.9, 0.9), (W / 2 - 0.12, fl + 1.55, 0.4))]}},
            {"name": "door", "material": "trim", "shape": box((0.86, 1.96, 0.05), (-2.2, fl + 0.98, D / 2 - 0.1))},
            {"name": "porch", "material": "trim", "shape": {"op": "union", "children": [
                box((2.2, 0.12, 1.3), (-2.2, fl - 0.06, D / 2 + 0.65)),
                box((1.2, 0.12, 0.4), (-2.2, 0.18, D / 2 + 1.5))]}},
            {"name": "chimney", "material": "chimney", "shape": {"op": "translate",
                "offset": [1.8, fl + H + rise * 0.5, -0.8], "children": [
                    {"op": "cylinder", "radius": 0.11, "height": 1.9, "center": False},
                    {"op": "translate", "offset": [0, 1.9, 0], "children": [
                        {"op": "cylinder", "radius": 0.2, "height": 0.08, "center": False}]}]}},
        ],
    }
    for name, parts in groups.items():
        used = {p["material"] for p in parts}
        recipe = {"segments": 24, "hard_angle_deg": 35, "uv_scale": 1.0,
                  "materials": {k: v for k, v in mats.items() if k in used},
                  "lint": {"single_assembly": False}, "parts": parts}
        with open(os.path.join(REC, f"{name}.recipe.json"), "w", encoding="utf-8") as f:
            json.dump(recipe, f, indent=1)
    global CHIMNEY_TOP
    CHIMNEY_TOP = (1.8, fl + H + rise * 0.5 + 2.0, -0.8)

    # conifer: tapered trunk + drooping tiers of thin cones (spruce-like silhouette), 20 m
    tiers = []
    for i in range(9):
        t = i / 8.0
        y = 1.0 + t * 17.0
        r = 2.5 * (1.0 - t) ** 0.85 + 0.3
        tiers.append({"op": "translate", "offset": [0, y, 0], "children": [
            {"op": "rotate", "degrees": [0, i * 37.0, 0], "children": [
                {"op": "cylinder", "radius": r, "radius_top": 0.2, "height": 5.0 - 2.2 * t,
                 "segments": 11, "center": False}]}]})
    conifer = {
        "segments": 10, "hard_angle_deg": 50, "uv_scale": 1.0,
        "materials": {"bark": {"base_color": [1, 1, 1, 1], "roughness": 0.9},
                      "needles": {"base_color": [0.028, 0.05, 0.022, 1], "roughness": 0.75}},
        "lint": {"single_assembly": False},
        "parts": [
            {"name": "trunk", "material": "bark", "shape": {"op": "cylinder", "radius": 0.32,
                                                              "radius_top": 0.04, "height": 20.5,
                                                              "center": False, "segments": 10}},
            {"name": "crown", "material": "needles", "shape": {"op": "union", "children": tiers}},
        ],
    }
    with open(os.path.join(REC, "conifer.recipe.json"), "w", encoding="utf-8") as f:
        json.dump(conifer, f, indent=1)

    # undergrowth bush: cluster of squashed spheres
    rng = np.random.default_rng(91)
    blobs = []
    for _ in range(7):
        a = rng.uniform(0, 2 * math.pi)
        d = rng.uniform(0.0, 0.45)
        s = rng.uniform(0.35, 0.6)
        blobs.append({"op": "translate", "offset": [math.cos(a) * d, s * 0.55, math.sin(a) * d], "children": [
            {"op": "scale", "factor": [s, s * 0.7, s], "children": [{"op": "sphere", "radius": 1.0, "segments": 10}]}]})
    bush = {
        "segments": 10, "hard_angle_deg": 60, "uv_scale": 1.0,
        "materials": {"leaf": {"base_color": [0.05, 0.10, 0.025, 1], "roughness": 0.7}},
        "lint": {"single_assembly": False},
        "parts": [{"name": "leaves", "material": "leaf", "shape": {"op": "union", "children": blobs}}],
    }
    with open(os.path.join(REC, "bush.recipe.json"), "w", encoding="utf-8") as f:
        json.dump(bush, f, indent=1)
    # fern: 11 flattened tapered blades fanned around +Y, tilted up
    fern = {
        "segments": 6, "hard_angle_deg": 80, "uv_scale": 1.0,
        "materials": {"frond": {"base_color": [0.035, 0.07, 0.015, 1], "roughness": 0.92}},
        "lint": {"single_assembly": False},
        "parts": [{"name": "fronds", "material": "frond", "shape": {"op": "scale", "factor": [1.0, 0.35, 1.0],
                   "children": [{"op": "union", "children": [
                       {"op": "rotate", "degrees": [0, i * (360.0 / 11), 0], "children": [
                           {"op": "rotate", "degrees": [-70, 0, 0], "children": [
                               {"op": "translate", "offset": [0, 0.5, 0], "children": [
                                   {"op": "scale", "factor": [1.0, 1.0, 0.25], "children": [
                                       {"op": "cylinder", "radius": 0.16, "radius_top": 0.015, "height": 1.0,
                                        "segments": 4}]}]}]}]} for i in range(11)]}]}}],
    }
    with open(os.path.join(REC, "fern.recipe.json"), "w", encoding="utf-8") as f:
        json.dump(fern, f, indent=1)


# ---------------------------------------------------------------- scene
CABIN_YAW = -20.0


def rot_y(p, deg):
    a = math.radians(deg)
    x, y, z = p
    return (x * math.cos(a) + z * math.sin(a), y, -x * math.sin(a) + z * math.cos(a))


def hero_trees(height_at, seed=5):
    rng = np.random.default_rng(seed)
    pts = [(-9.5, 3.0, 1.0), (-14.0, -4.0, 0.9), (13.5, -6.0, 0.85), (10.0, -11.5, 0.9), (16.0, 1.5, 0.8),
           (4.0, -13.5, 1.0), (15.5, -12.0, 0.85), (-9.5, 12.0, 0.8)]
    tries = 0
    while len(pts) < 90 and tries < 20000:
        tries += 1
        x, z = rng.uniform(-60, 60), rng.uniform(-45, 60)
        dc = math.hypot(x - CABIN[0], z - CABIN[1])
        if dc < 10.5 or dc > 62:
            continue
        pdist = min(float(seg_dist(np.array(x), np.array(z), a, b)) for a, b in zip(PATH[:-1], PATH[1:]))
        if pdist < 3.0:
            continue
        lx, lz, rx, rz = LAKE
        if ((x - lx) / rx) ** 2 + ((z - lz) / rz) ** 2 < 1.25:
            continue
        if -32.0 < x < 2.0 and z < 6.0:
            continue  # view corridor to the lake left of the cabin
        if any(math.hypot(x - px, z - pz) < 5.5 for px, pz, _ in pts):
            continue
        pts.append((x, z, float(rng.uniform(0.55, 1.0))))
    return pts


def build_scene(height_at):
    gy = height_at(*CABIN)
    trees = hero_trees(height_at)
    local = lambda x, z: [x - ORIGIN[0], 0.0, z - ORIGIN[1]]
    # hero tree species: 0 hemlock, 1 spruce, 2 alder (alders on the cabin's far right, like the concept)
    def kind(i, x, z):
        if x > CABIN[0] + 6 and z < CABIN[1] + 8 and i % 3 != 0:
            return 2
        return 0 if i % 5 in (0, 1, 3) else 1

    def hero(k):
        return [{"position": [x - ORIGIN[0], 0.0, z - ORIGIN[1]], "yaw_deg": float((i * 47) % 360),
                 "scale": sc * (1.0 if k != 2 else 0.9)}
                for i, (x, z, sc) in enumerate(trees) if kind(i, x, z) == k]
    ents = []
    ents.append({"id": "player", "components": {
        "Transform": {"position": [START[0], height_at(*START) + 1.65, START[1]],
                      "rotation_euler_deg": [3.0, -5.0, 0.0]},
        "Camera": {"fov_deg": 62.0, "near_plane": 0.08, "far_plane": 4000.0, "primary": True},
        "CharacterController": {"radius": 0.3, "height": 1.75, "eye_height": 1.6, "max_slope_deg": 40.0,
                                "step_height": 0.3},
        "ScriptComponent": {"module_path": "scripts/fp_walker.ts", "props_json": "{}"},
        "AudioListener": {}}})
    ents.append({"id": "review_cam", "components": {
        "Transform": {"position": [70.0, 55.0, 75.0], "rotation_euler_deg": [-24.0, 40.0, 0.0]},
        "Camera": {"fov_deg": 60.0, "near_plane": 0.3, "far_plane": 2000.0, "primary": False}}})
    ents.append({"id": "sun", "components": {
        "Transform": {"rotation_euler_deg": [-6.0, 200.0, 0.0]},
        "DirectionalLight": {"color": [1.0, 0.62, 0.32], "intensity_lux": 45000.0, "cast_shadows": True,
                             "shadow_max_distance": 90.0}}})
    ents.append({"id": "sky", "components": {
        "SkyAtmosphere": {"dynamic_sky": True, "sun_intensity": 22.0, "cloud_enabled": True,
                          "cloud_coverage": 0.38, "cloud_type": 0.35, "cloud_density": 0.8,
                          "cloud_base_m": 1600.0, "cloud_thickness_m": 1800.0, "cloud_wind": [4.0, 1.0]},
        "PostProcessVolume": {"bloom_intensity": 0.12, "bloom_threshold": 0.9, "taa_enabled": True,
                              "volumetric_fog_enabled": True, "fog_density": 0.012, "fog_anisotropy": 0.75,
                              "fog_max_distance": 2000.0, "fog_height_falloff": 0.02, "fog_base_height": 0.0,
                              "aerial_perspective_strength": 1.3, "gtao_radius": 1.5, "gtao_intensity": 1.0,
                              "tonemap_look": 1, "tonemap_contrast": 1.05, "tonemap_saturation": 1.05,
                              "exposure_ev": 0.0, "auto_exposure_enabled": True, "min_ev": -8.0, "max_ev": 8.0,
                              "white_balance": [1.05, 1.0, 0.92], "vignette_intensity": 0.22,
                              "contact_shadows_enabled": True, "micro_shadow_intensity": 0.6},
        "WindSettings": {"direction": [0.8, 0.6], "strength": 0.5, "gust_strength": 0.35}}})
    ents.append({"id": "terrain", "components": {
        "Transform": {"position": [ORIGIN[0], 0.0, ORIGIN[1]]},
        "Terrain": {
            "heightmap": "terrain/height.r16", "heightmap_width": HM_N, "heightmap_height": HM_N,
            "sample_spacing_m": SPACING, "height_scale": H_SCALE, "height_offset": H_OFFSET,
            "splatmaps": ["terrain/splat.png"],
            "layers": [
                {"albedo": f"textures/{n}_albedo.png", "normal": f"textures/{n}_normal.png",
                 "orm": f"textures/{n}_orm.png", "height": f"textures/{n}_height.png", "tiling_m": t}
                for n, t in (("forest_floor", 3.0), ("gravel", 1.1), ("rock", 6.0), ("mud", 2.5))],
            "cliff_layer": 2, "cliff_slope_threshold": 0.7, "macro_albedo": "terrain/macro.png",
            "macro_tint_strength": 0.3, "anti_tiling": True, "compress_layers": True,
            "steep_detail_tiling_m": 24.0, "detail_fade_start_m": 50.0, "detail_fade_end_m": 160.0},
        "FoliageField": {"seed": 7, "max_instances": 600000, "placement_masks": ["terrain/foliage_mask.png"],
            "species": [
                {"mesh": "meshes/hemlock.glb", "lod1_mesh": "meshes/hemlock_lod1.glb",
                 "density_per_m2": 0.012, "splat_layer": 0, "min_splat_weight": 0.5, "min_scale": 0.6,
                 "max_scale": 1.25, "min_normal_y": 0.4, "lod1_distance_m": 40.0, "impostor_distance_m": 110.0,
                 "cull_distance_m": 1800.0, "fade_width_m": 8.0, "trunk_sway": 0.3, "branch_flutter": 0.5,
                 "leaf_jitter": 0.6, "placements": hero(0),
                 "part_materials": [{"part": "needles", "material": "materials/needles_hemlock.yun.mat.json"}]},
                {"mesh": "meshes/spruce.glb", "lod1_mesh": "meshes/spruce_lod1.glb",
                 "density_per_m2": 0.008, "splat_layer": 0, "min_splat_weight": 0.5, "min_scale": 0.6,
                 "max_scale": 1.2, "min_normal_y": 0.4, "lod1_distance_m": 40.0, "impostor_distance_m": 110.0,
                 "cull_distance_m": 1800.0, "fade_width_m": 8.0, "trunk_sway": 0.3, "branch_flutter": 0.4,
                 "leaf_jitter": 0.5, "placements": hero(1),
                 "part_materials": [{"part": "needles", "material": "materials/needles_spruce.yun.mat.json"}]},
                {"mesh": "meshes/alder.glb", "lod1_mesh": "meshes/alder_lod1.glb",
                 "density_per_m2": 0.0015, "splat_layer": 0, "min_splat_weight": 0.5, "min_scale": 0.8,
                 "max_scale": 1.2, "min_normal_y": 0.7, "max_height_m": 120.0, "lod1_distance_m": 35.0,
                 "impostor_distance_m": 90.0, "cull_distance_m": 1200.0, "fade_width_m": 8.0,
                 "placements": hero(2),
                 "part_materials": [{"part": "leaves", "material": "materials/leaves_alder.yun.mat.json"}]},
                {"mesh": "meshes/fern_b.glb", "density_per_m2": 0.9, "splat_layer": 1, "min_splat_weight": 0.35,
                 "min_scale": 0.7, "max_scale": 1.4, "min_normal_y": 0.7, "impostor_distance_m": 0.0,
                 "cull_distance_m": 60.0, "fade_width_m": 10.0, "cast_shadows": True,
                 "part_materials": [{"part": "frond", "material": "materials/fern_frond.yun.mat.json"}]},
                {"mesh": "meshes/shrub_b.glb", "part_materials": [{"part": "leaves", "material": "materials/leaf_palmate.yun.mat.json"}],
                 "density_per_m2": 0.12, "splat_layer": 1, "min_splat_weight": 0.4,
                 "min_scale": 0.7, "max_scale": 1.4, "min_normal_y": 0.7, "impostor_distance_m": 0.0,
                 "cull_distance_m": 70.0, "fade_width_m": 8.0, "cast_shadows": True}]}}})
    ents.append({"id": "lake", "components": {
        "Transform": {"position": [LAKE[0], 0.0, LAKE[1]]},
        "WaterSurface": {"sea_level_y": WATER_Y, "wave_height_m": 0.06, "wave_length_m": 5.0, "wind_speed_mps": 2.0,
                         "choppiness": 0.2, "absorption_rgb": [0.35, 0.12, 0.08], "scatter_color": [0.02, 0.08, 0.07],
                         "scatter_strength": 0.6, "shore_foam_intensity": 0.05, "crest_foam_intensity": 0.0,
                         "reflection_mode": "ssr", "bounds_xz": [LAKE[0] - LAKE[2] - 15, LAKE[1] - LAKE[3] - 15, LAKE[0] + LAKE[2] + 15, LAKE[1] + LAKE[3] + 15],
                         "edge_softness_m": 2.0, "caustics_intensity": 0.3}}})
    for name, mat in (("cabin_wood", "materials/wood_planks.yun.mat.json"),
                      ("cabin_roof", "materials/metal_roof.yun.mat.json"), ("cabin_trim", "")):
        comps = {"Transform": {"position": [CABIN[0], gy, CABIN[1]], "rotation_euler_deg": [0.0, CABIN_YAW, 0.0]},
                 "MeshRenderer": {"mesh": f"meshes/{name}.glb", "material": mat}}
        if name != "cabin_roof":
            comps["Collider"] = {"shape": "mesh"}
            comps["RigidBody"] = {"motion_type": "static"}
        ents.append({"id": name, "components": comps})
    cx, cy, cz = rot_y(CHIMNEY_TOP, CABIN_YAW)
    ents.append({"id": "chimney_smoke", "components": {
        "Transform": {"position": [CABIN[0] + cx, gy + cy, CABIN[1] + cz]},
        "VfxEffect": {"recipe": "vfx/chimney_smoke.yun.vfx.json", "tier": "medium"}}})
    for i, (x, z, sc) in enumerate(trees):
        ents.append({"id": f"tree_col_{i:02d}", "components": {
            "Transform": {"position": [x, height_at(x, z) + 3.0, z]},
            "Collider": {"shape": "capsule", "radius": 0.45 * sc, "height": 6.0},
            "RigidBody": {"motion_type": "static"}}})
    os.makedirs(os.path.join(ROOT, "materials"), exist_ok=True)
    for mname, tex, tr in (("needles_hemlock", "spray_hemlock", 0.6), ("needles_spruce", "spray_spruce", 0.6),
                           ("leaves_alder", "leaf_cluster", 0.6), ("fern_frond", "fern_frond", 0.6),
                           ("leaf_palmate", "leaf_palmate", 0.6)):
        mat = {"version": "1.0", "shader": "pbr_deferred", "alpha_mode": "mask", "alpha_cutoff": 0.5, "double_sided": True,
               "textures": {"albedo": {"path": f"textures/{tex}_albedo.png", "color_space": "srgb"},
                            "metallic_roughness": {"path": f"textures/{tex}_orm.png", "color_space": "linear"},
                            "normal": {"path": f"textures/{tex}_normal.png", "color_space": "linear"}},
               "scalars": {"metallic": 0.0, "roughness": 1.5, "translucency": tr}, "vectors": {"base_color": [1, 1, 1, 1]}}
        with open(os.path.join(ROOT, "materials", f"{mname}.yun.mat.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(mat, f, indent=1)
    scene = {"version": "1.0",
             "settings": {"fixed_dt": 0.016666668, "seed": 42, "gravity": [0.0, -9.81, 0.0]},
             "entities": ents}
    with open(os.path.join(ROOT, "forest_cabin.yun.scene.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(scene, f, indent=1)
    os.makedirs(os.path.join(ROOT, "vfx"), exist_ok=True)
    smoke = {"version": "0", "name": "chimney_smoke", "seed": 3, "prewarm_sec": 6.0,
             "bounds": {"min": [-2.0, 0.0, -2.0], "max": [2.0, 6.0, 2.0]},
             "layers": [{"name": "smoke", "motif": "smoke", "count": 60, "lifetime_sec": 7.0,
                         "size": [0.4, 2.6], "color_start": [0.55, 0.55, 0.58, 0.22],
                         "color_end": [0.6, 0.6, 0.65, 0.0]}]}
    with open(os.path.join(ROOT, "vfx", "chimney_smoke.yun.vfx.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(smoke, f, indent=1)
    return len(trees)


if __name__ == "__main__":
    import sys
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from tex_b import build_textures_b
    from veg_gen import build_vegetation
    height_at = build_terrain()
    build_textures()
    build_textures_b(TEX)
    veg = build_vegetation(os.path.join(ROOT, "meshes"), TEX)
    build_recipes()
    n_trees = build_scene(height_at)
    info = {"hero_trees": n_trees, "vegetation": veg, "cabin_ground_y": float(height_at(*CABIN)), "start_ground_y": float(height_at(*START)),
            "water_y": WATER_Y}
    with open(os.path.join(TER, "layout.json"), "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)
    print(json.dumps(info))
