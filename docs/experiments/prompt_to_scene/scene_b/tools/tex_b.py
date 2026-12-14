# Path B surface textures (1024^2, tileable): forest floor (moss + needle litter + twigs), wet dark
# gravel, weathered dark-stained lap siding, corrugated dark metal roof. Overwrites path A's set of the
# same names, so the scene / material wiring is unchanged. Pure numpy + Pillow, deterministic.
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from veg_gen import fbm_periodic, normal_map, srgb_to_lin


def save_set(tex, name, alb_lin, height, rough, ao, metal=0.0, nstrength=8.0):
    srgb = np.clip(alb_lin, 0, 1) ** (1 / 2.2)
    Image.fromarray((srgb * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(tex, f"{name}_albedo.png"))
    Image.fromarray(normal_map(height, nstrength), "RGB").save(os.path.join(tex, f"{name}_normal.png"))
    orm = np.stack([np.clip(ao, 0, 1), np.clip(rough, 0, 1), np.full_like(height, metal)], -1)
    Image.fromarray((orm * 255 + 0.5).astype(np.uint8), "RGB").save(os.path.join(tex, f"{name}_orm.png"))
    Image.fromarray((np.clip(height, 0, 1) * 255).astype(np.uint8), "L").save(os.path.join(tex, f"{name}_height.png"))


def lerp3(a, b, t):
    a, b = np.asarray(a)[None, None], np.asarray(b)[None, None]
    return a * (1 - t[..., None]) + b * t[..., None]


def wrap_lines(n, count, len_rng, width_rng, seed, col_fn):
    """Random line segments on a tileable n x n canvas (drawn 9x offset): returns rgb, height, mask."""
    rng = np.random.default_rng(seed)
    col = Image.new("RGB", (n, n), (0, 0, 0))
    hgt = Image.new("L", (n, n), 0)
    msk = Image.new("L", (n, n), 0)
    dc, dh, dm = ImageDraw.Draw(col), ImageDraw.Draw(hgt), ImageDraw.Draw(msk)
    for i in range(count):
        x, y = rng.uniform(0, n, 2)
        a = rng.uniform(0, math.pi)
        L = rng.uniform(*len_rng)
        w = int(rng.uniform(*width_rng))
        c = col_fn(rng)
        hv = int(120 + 135 * (i / count))  # later = on top
        for ox in (-n, 0, n):
            for oy in (-n, 0, n):
                p0 = (x + ox, y + oy)
                p1 = (x + ox + math.cos(a) * L, y + oy + math.sin(a) * L)
                dc.line([p0, p1], fill=c, width=w)
                dh.line([p0, p1], fill=hv, width=w)
                dm.line([p0, p1], fill=255, width=w)
    return (np.asarray(col).astype(np.float64) / 255.0, np.asarray(hgt).astype(np.float64) / 255.0,
            np.asarray(msk).astype(np.float64) / 255.0)


def blobs(n, count, rmin, rmax, seed, squash=1.0):
    """Tileable pebble field: height (domes), per-pebble id color in [0,1], cover mask."""
    rng = np.random.default_rng(seed)
    h = np.zeros((n, n))
    cid = np.zeros((n, n))
    for _ in range(count):
        cx, cy = rng.uniform(0, n, 2)
        r = rng.uniform(rmin, rmax)
        ang = rng.uniform(0, math.pi)
        ecc = rng.uniform(0.6, 1.0) * squash
        rr = int(math.ceil(r)) + 1
        xs = np.arange(int(cx) - rr, int(cx) + rr + 1)
        ys = np.arange(int(cy) - rr, int(cy) + rr + 1)
        dx = (xs - cx)[None, :]
        dy = (ys - cy)[:, None]
        ux = dx * math.cos(ang) + dy * math.sin(ang)
        uy = (-dx * math.sin(ang) + dy * math.cos(ang)) / ecc
        d = np.sqrt(ux * ux + uy * uy) / r
        dome = np.sqrt(np.clip(1 - d * d, 0, 1)) ** 0.7 * (0.5 + 0.5 * r / rmax)
        iy, ix = ys % n, xs % n
        sub = h[np.ix_(iy, ix)]
        upd = dome > sub
        sub[upd] = dome[upd]
        h[np.ix_(iy, ix)] = sub
        c = cid[np.ix_(iy, ix)]
        c[upd] = rng.uniform()
        cid[np.ix_(iy, ix)] = c
    return h, cid


def build_textures_b(tex):
    n = 1024
    # ---------------- forest floor: moss carpet, needle litter, dark humus, twigs
    f_big = fbm_periodic(n, 1.6, 101, lo=2)
    f_mid = fbm_periodic(n, 1.0, 102, lo=12)
    f_fine = fbm_periodic(n, 0.5, 103, lo=60)
    moss_m = np.clip((f_big - 0.42) * 4.5, 0, 1)
    moss_tuft = fbm_periodic(n, 0.3, 104, lo=120)  # tiny moss bumps
    humus = lerp3(srgb_to_lin([38, 28, 20]), srgb_to_lin([60, 45, 30]), f_mid)
    moss = lerp3(srgb_to_lin([52, 72, 24]), srgb_to_lin([96, 118, 42]), np.clip(moss_tuft * 1.3 * f_mid, 0, 1))
    needle_col = lambda r: tuple(int(c * r.uniform(0.7, 1.15)) for c in ((112, 78, 50) if r.uniform() < 0.6 else (84, 64, 44)))
    nc, nh, nm = wrap_lines(n, 6000, (8, 22), (2, 3), 105, needle_col)
    twig_col = lambda r: tuple(int(c * r.uniform(0.6, 1.1)) for c in (70, 55, 40))
    tc, th, tm = wrap_lines(n, 70, (40, 160), (4, 8), 106, twig_col)
    litter_vis = 0.75 * nm * (1 - 0.9 * moss_m)  # moss covers most litter
    alb = humus * (1 - moss_m[..., None]) + moss * moss_m[..., None]
    nlin = srgb_to_lin(nc * 255)
    alb = alb * (1 - litter_vis[..., None]) + nlin * litter_vis[..., None]
    tvis = tm * (1 - 0.6 * moss_m)
    alb = alb * (1 - tvis[..., None]) + srgb_to_lin(tc * 255) * tvis[..., None]
    alb *= (0.8 + 0.4 * f_fine)[..., None]
    hgt = 0.35 * f_mid + 0.25 * moss_m * (0.5 + moss_tuft) + 0.25 * nh * litter_vis + 0.35 * th * tvis
    hgt = np.clip(hgt, 0, 1)
    ao = 0.55 + 0.45 * np.clip(hgt * 1.6, 0, 1)
    save_set(tex, "forest_floor", alb, hgt, 0.88 - 0.1 * moss_m, ao, nstrength=14)
    # ---------------- gravel: small dark wet angular stones packed, darker interstices
    ph, pid = blobs(n, 9000, 5.0, 13.0, 111, squash=0.85)
    g = fbm_periodic(n, 1.2, 112, lo=6)
    hue = (pid * 7.31) % 1.0
    gray = lerp3(srgb_to_lin([70, 70, 72]), srgb_to_lin([125, 122, 116]), pid)
    warm = lerp3(srgb_to_lin([92, 82, 70]), srgb_to_lin([120, 106, 88]), pid)
    stone = np.where((hue > 0.8)[..., None], warm, gray) * 0.42
    stone *= (0.75 + 0.5 * g)[..., None] * (0.6 + 0.4 * np.clip(ph * 1.5, 0, 1))[..., None]
    mud = srgb_to_lin([34, 30, 26])[None, None] * (0.8 + 0.4 * g[..., None])
    cover = np.clip(ph * 6, 0, 1)[..., None]
    alb = mud * (1 - cover) + stone * cover
    wet = np.clip((g - 0.55) * 3, 0, 1)  # damp patches: darker, glossier
    alb *= (1 - 0.35 * wet)[..., None]
    save_set(tex, "gravel", alb, ph * 0.9 + 0.1 * g, 0.86 - 0.2 * wet * cover[..., 0] + 0.1 * (1 - cover[..., 0]),
             0.45 + 0.55 * np.clip(ph * 2.5, 0, 1), nstrength=18)
    # ---------------- lap siding (u along the wall, v up; 8 boards per tile), dark brown stain, weathered
    yy, xx = np.mgrid[0:n, 0:n] / n
    nb = 8
    board = np.floor(yy * nb).astype(int)
    v = (yy * nb) % 1.0
    rng = np.random.default_rng(121)
    tone = rng.uniform(0.75, 1.2, nb)[board]
    shift = rng.uniform(0, 1, nb)[board]
    grain_n = np.repeat(fbm_periodic(n, 1.0, 122, lo=3)[:, :1], n, 1) * 0.5 + fbm_periodic(n, 1.0, 122, lo=3) * 0.5
    grain = 0.5 + 0.5 * np.sin((yy * nb * 55) + 9 * np.roll(grain_n, (shift * n).astype(int)[:, 0], 1) * 1.0 + 0 * xx)
    fine = fbm_periodic(n, 0.6, 123, lo=40)
    knots = np.clip((fbm_periodic(n, 2.2, 124, lo=6) - 0.8) * 8, 0, 1)
    # butt joints: one vertical seam per board at a random x
    seam_x = rng.uniform(0, 1, nb)[board]
    has_seam = (rng.uniform(0, 1, nb) < 0.0)[board]
    seam = np.exp(-((((xx - seam_x + 0.5) % 1.0) - 0.5) ** 2) / 2e-6) * has_seam
    # lap profile: board thickens downward, shadow line under the lap edge
    prof = 0.3 + 0.7 * v
    shadow = np.clip(1 - (v / 0.06), 0, 1) ** 1.5  # just below the upper board's edge (v near 0 = top? v grows down)
    stain = srgb_to_lin([52, 36, 26])
    alb = stain[None, None] * (tone * (0.8 + 0.25 * grain) * (0.85 + 0.3 * fine))[..., None]
    weather = np.clip((fbm_periodic(n, 1.4, 125, lo=2) - 0.55) * 2.0, 0, 1) * (0.6 + 0.4 * fine) * 0.6
    alb = alb * (1 - 0.45 * weather[..., None]) + srgb_to_lin([105, 92, 80])[None, None] * 0.45 * weather[..., None]
    alb *= (1 - 0.55 * knots)[..., None]
    alb *= (1 - 0.75 * shadow - 0.6 * seam)[..., None]
    hgt = np.clip(0.6 * prof + 0.15 * grain * (0.5 + fine) - 0.4 * seam - 0.3 * knots, 0, 1)
    save_set(tex, "wood_planks", alb, hgt, 0.78 + 0.15 * weather, 1 - 0.6 * shadow - 0.4 * seam, nstrength=10)
    # ---------------- corrugated / ribbed metal roof (ribs along v, 8 per tile), dark painted, worn
    u = (xx * 8) % 1.0
    rib = 0.5 + 0.5 * np.cos(u * 2 * math.pi)
    rib = rib ** 3
    dirtn = fbm_periodic(n, 1.3, 131, lo=3)
    streak = fbm_periodic(n, 1.0, 132, lo=4)
    streak = np.clip((np.repeat(streak[:1], n, 0) * 0.5 + streak * 0.5 - 0.5) * 3, 0, 1)  # run-off streaks along v
    paint = srgb_to_lin([52, 48, 46])
    rust = srgb_to_lin([88, 60, 40])
    alb = lerp3(paint, rust, np.clip((dirtn - 0.62) * 4, 0, 1) * 0.7)
    alb *= (0.85 + 0.25 * streak)[..., None]
    moss_roof = 0.5 * np.clip((fbm_periodic(n, 1.8, 133, lo=2) - 0.8) * 5, 0, 1) * (1 - rib)
    alb = alb * (1 - moss_roof[..., None]) + srgb_to_lin([60, 72, 30])[None, None] * moss_roof[..., None]
    save_set(tex, "metal_roof", alb, 0.85 * rib + 0.05 * dirtn, 0.45 + 0.3 * dirtn + 0.3 * moss_roof,
             0.7 + 0.3 * rib, metal=0.55, nstrength=12)
