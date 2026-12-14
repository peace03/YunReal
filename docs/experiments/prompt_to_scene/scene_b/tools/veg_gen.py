# Path B vegetation generator: procedural trees (trunk + branch skeleton + alpha needle / leaf cards),
# ferns and broadleaf shrubs written straight to .glb (embedded PNG textures, MASK alpha, COLOR_0 wind
# weights + thickness), plus the painted card textures (needle sprays, fern fronds, leaves, bark).
# Pure numpy + Pillow, deterministic (fixed seeds). Imported by gen_assets.py.
import io
import json
import math
import os
import struct

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

# ---------------------------------------------------------------- small math helpers


def nrm(v):
    v = np.asarray(v, dtype=np.float64)
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    return v / np.maximum(n, 1e-9)


def srgb_to_lin(c):
    c = np.asarray(c, dtype=np.float64) / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def png_bytes(arr, mode):
    b = io.BytesIO()
    Image.fromarray(arr, mode).save(b, "PNG", optimize=False)
    return b.getvalue()


def fbm_periodic(n, beta, seed, lo=1.0, m=None):
    """Tileable fractal noise in [0, 1] (FFT-filtered white noise, 1/f^beta), n rows x m cols."""
    m = m or n
    rng = np.random.default_rng(seed)
    f = np.fft.fftfreq(n)[:, None] ** 2 * n * n + np.fft.fftfreq(m)[None, :] ** 2 * m * m
    f = np.sqrt(f)
    amp = np.where(f < lo, 0.0, 1.0 / np.maximum(f, 1.0) ** beta)
    out = np.real(np.fft.ifft2(np.fft.fft2(rng.standard_normal((n, m))) * amp))
    out -= out.min()
    return out / max(out.max(), 1e-9)


def normal_map(h, strength):
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5
    nx, ny, nz = -gx * strength, gy * strength, np.ones_like(h)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    rgb = np.stack([nx / ln, ny / ln, nz / ln], -1) * 0.5 + 0.5
    return (rgb * 255 + 0.5).astype(np.uint8)


# ---------------------------------------------------------------- card painting (2x supersampled)


class Card:
    """RGBA color + height canvas painted at 2x and box-downsampled; transparent texels get the
    blurred color of the painted ones (no dark fringes in mips)."""

    def __init__(self, w, h, ss=2):
        self.w, self.h, self.ss = w, h, ss
        self.col = Image.new("RGBA", (w * ss, h * ss), (0, 0, 0, 0))
        self.hgt = Image.new("L", (w * ss, h * ss), 0)
        self.dc = ImageDraw.Draw(self.col)
        self.dh = ImageDraw.Draw(self.hgt)

    def P(self, u, v):  # normalized -> canvas px
        return (u * self.w * self.ss, v * self.h * self.ss)

    def line(self, a, b, width_px, rgb, hval=200):
        wpx = max(1, int(round(width_px * self.ss)))
        pa, pb = self.P(*a), self.P(*b)
        self.dc.line([pa, pb], fill=tuple(int(c) for c in rgb) + (255,), width=wpx)
        self.dh.line([pa, pb], fill=int(hval), width=wpx)
        if wpx >= 3:
            r = wpx / 2
            for p in (pa, pb):
                self.dc.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=tuple(int(c) for c in rgb) + (255,))

    def poly(self, pts, rgb, hval=160):
        pp = [self.P(*p) for p in pts]
        self.dc.polygon(pp, fill=tuple(int(c) for c in rgb) + (255,))
        self.dh.polygon(pp, fill=int(hval))

    def finish(self, nstrength=3.0, rough=0.6):
        col = self.col.resize((self.w, self.h), Image.BOX)
        hgt = self.hgt.filter(ImageFilter.GaussianBlur(self.ss * 0.8)).resize((self.w, self.h), Image.BOX)
        a = np.asarray(col).astype(np.float64)
        alpha = a[..., 3:4] / 255.0
        rgb = a[..., :3]
        # color bleed: blurred premultiplied / blurred alpha, several radii
        prem = Image.fromarray(np.clip(np.concatenate([rgb * alpha, alpha * 255], -1), 0, 255).astype(np.uint8))
        fill = rgb.copy()
        filled = alpha[..., 0] > 0.02
        fill[filled] = rgb[filled] / np.maximum(alpha[filled], 1e-3)
        for r in (2, 6, 16, 40):
            bl = np.asarray(prem.filter(ImageFilter.GaussianBlur(r))).astype(np.float64)
            ba = bl[..., 3:4] / 255.0
            cand = bl[..., :3] / np.maximum(ba, 1e-4)
            take = (~filled) & (ba[..., 0] > 0.004)
            fill[take] = cand[take]
            filled = filled | take
        fill[~filled] = rgb[filled].mean(0) if filled.any() else 0
        mot = fbm_periodic(max(self.w, self.h), 1.1, self.w * 7 + self.h, lo=2)[:self.h, :self.w]
        fill = fill * (0.78 + 0.44 * mot)[..., None]
        rgba = np.concatenate([np.clip(fill, 0, 255), alpha * 255], -1).astype(np.uint8)
        h = np.asarray(hgt).astype(np.float64) / 255.0
        nm = normal_map(h, nstrength)
        orm = np.zeros((self.h, self.w, 3), np.uint8)
        orm[..., 0] = (200 + 55 * h).astype(np.uint8)
        orm[..., 1] = int(rough * 255)
        return rgba, nm, orm


def paint_conifer_spray(seed, w=512, h=1024, kind="hemlock"):
    """Flat feathery conifer spray: main axis base (v=1) -> tip (v=0), alternate side twigs, two-ranked needles."""
    rng = np.random.default_rng(seed)
    c = Card(w, h)
    asp = h / w

    def needles_along(p0, p1, density, nlen, base_rgb, tip_rgb, side_ang):
        d = np.subtract(p1, p0)
        L = math.hypot(d[0], d[1] * asp)
        n = max(2, int(L * density))
        ang0 = math.atan2(d[1] * asp, d[0])
        for i in range(n):
            t = (i + rng.uniform(0, 0.6)) / n
            px, py = p0[0] + d[0] * t, p0[1] + d[1] * t
            tipmix = min(1.0, max(0.0, (t - 0.55) / 0.45)) * rng.uniform(0.6, 1.0)
            col = np.array(base_rgb) * (1 - tipmix) + np.array(tip_rgb) * tipmix
            col = col * rng.uniform(0.8, 1.15)
            ln = nlen * rng.uniform(0.75, 1.15) * (1.0 - 0.35 * t)
            for s in (-1, 1):
                a = ang0 + s * side_ang * rng.uniform(0.85, 1.15)
                ex = px + math.cos(a) * ln
                ey = py + math.sin(a) * ln / asp
                c.line((px, py), (ex, ey), 2.0 + 0.8 * rng.uniform(), col, hval=170 + 60 * rng.uniform())

    if kind == "hemlock":
        base, tip, stem = (30, 52, 24), (78, 108, 44), (70, 52, 34)
        nlen, dens, side_ang = 0.05, 150, math.radians(76)
    else:  # spruce: stiffer, bluish-dark, needles all round (denser, shorter angle)
        base, tip, stem = (28, 45, 30), (60, 86, 52), (80, 60, 40)
        nlen, dens, side_ang = 0.055, 200, math.radians(62)
    # main axis (slightly sinuous)
    pts = []
    for i in range(25):
        t = i / 24
        pts.append((0.5 + 0.03 * math.sin(t * 5 + seed), 0.985 - 0.95 * t))
    for a, b in zip(pts[:-1], pts[1:]):
        c.line(a, b, 3.2 - 1.8 * (1 - a[1]), stem, hval=120)
    side = 1
    t = 0.08
    while t < 0.93:
        i = int(t * 24)
        bx, by = pts[i]
        env = (1 - t) ** 0.65 * min(1.0, 0.4 + t * 4)
        Ls = 0.62 * env * rng.uniform(0.85, 1.1)
        ang = math.radians(-90 + side * rng.uniform(42, 60))  # up the card is -y
        ex, ey = bx + math.cos(ang) * Ls * 1.0, by + math.sin(ang) * Ls / asp * 1.0
        ex = min(max(ex, 0.03), 0.97)
        c.line((bx, by), (ex, ey), 1.8, stem, hval=110)
        needles_along((bx, by), (ex, ey), dens, nlen, base, tip, side_ang)
        # tertiary twiglets
        for k in range(1, 3):
            q = k / 3.0
            qx, qy = bx + (ex - bx) * q, by + (ey - by) * q
            a2 = ang + side * math.radians(-40) * (1 if k % 2 else -1)
            L2 = Ls * 0.38 * (1 - q * 0.5)
            fx, fy = qx + math.cos(a2) * L2, qy + math.sin(a2) * L2 / asp
            fx = min(max(fx, 0.03), 0.97)
            needles_along((qx, qy), (fx, fy), dens, nlen * 0.85, base, tip, side_ang)
        side = -side
        t += rng.uniform(0.032, 0.05)
    for a, b in zip(pts[:-1], pts[1:]):
        needles_along(a, b, dens, nlen, base, tip, side_ang)
    return c.finish(nstrength=4.0, rough=0.62)


def paint_fern_frond(seed, w=256, h=1024):
    """Sword/lady fern frond: rachis base (v=1) -> tip (v=0), alternate serrated pinnae."""
    rng = np.random.default_rng(seed)
    c = Card(w, h)
    asp = h / w
    rach = [(0.5 + 0.02 * math.sin(t * 4 + seed), 0.99 - 0.97 * t) for t in np.linspace(0, 1, 30)]
    t = 0.06
    side = 1
    while t < 0.985:
        i = min(int(t * 29), 28)
        bx, by = rach[i]
        env = math.sin(math.pi * min(1.0, (t - 0.02) / 0.98) ** 0.75) ** 0.7
        L = 0.47 * env * rng.uniform(0.9, 1.05)
        ang = math.radians(-90 + side * rng.uniform(62, 72))
        dx, dy = math.cos(ang), math.sin(ang) / asp
        hw = 0.06 * (0.45 + 0.55 * env)  # pinna half width, isotropic (u) units
        col = np.array([58, 98, 30]) * rng.uniform(0.85, 1.15) + np.array([20, 18, 4]) * t
        ix, iy = math.cos(ang), math.sin(ang)  # isotropic direction
        left, right = [], []
        nseg = 18
        for k in range(nseg + 1):
            s_ = k / nseg
            prof = min(1.0, s_ / 0.1) * (1 - s_) ** 0.6
            serr = 0.7 + 0.3 * abs(math.sin(s_ * math.pi * 9))
            ww = hw * prof * serr
            px, py = bx + dx * L * s_, by + dy * L * s_
            left.append((px - iy * ww, py + ix * ww / asp))
            right.append((px + iy * ww, py - ix * ww / asp))
        c.poly(left + right[::-1], col, hval=170)
        c.line((bx, by), (bx + dx * L * 0.95, by + dy * L * 0.95), 1.0, col * 1.25, hval=210)
        side = -side
        t += 0.026 + 0.012 * t
    for a, b in zip(rach[:-1], rach[1:]):
        c.line(a, b, 2.2, (70, 92, 38), hval=220)
    return c.finish(nstrength=3.0, rough=0.55)


def paint_broadleaf(seed, w=512, h=512, lobes=7, base=(62, 104, 34)):
    """One palmate serrated leaf (devil's club / maple-like), petiole at the bottom center (v=1)."""
    rng = np.random.default_rng(seed)
    c = Card(w, h)
    cx, cy = 0.5, 0.62
    R = 0.40
    pts = []
    for k in range(360):
        th = math.radians(k)
        # lobes in the upper fan, notch at the petiole (th = 90 deg = down in image)
        lob = abs(math.cos((th - math.pi / 2) * lobes / 2)) ** 0.6
        r = R * (0.55 + 0.45 * lob) * (1 + 0.04 * math.sin(k * 0.9))
        notch = math.exp(-((th - math.pi / 2) ** 2) / 0.05)
        r *= (1 - 0.7 * notch)
        pts.append((cx + r * math.cos(th), cy + r * math.sin(th)))
    col = np.array(base) * rng.uniform(0.9, 1.1)
    c.poly(pts, col, hval=150)
    # veins
    for j in range(lobes):
        th = math.pi / 2 + math.pi * (j - (lobes - 1) / 2) / (lobes - 1) * 1.55 + math.pi
        L = R * 0.9
        c.line((cx, cy), (cx + L * math.cos(th), cy + L * math.sin(th)), 1.6, col * 1.35, hval=210)
        for q in np.linspace(0.25, 0.8, 4):
            px, py = cx + L * q * math.cos(th), cy + L * q * math.sin(th)
            for s in (-1, 1):
                a2 = th + s * 0.8
                c.line((px, py), (px + 0.07 * math.cos(a2), py + 0.07 * math.sin(a2)), 0.8, col * 1.2, hval=185)
    c.line((cx, cy), (cx, 0.99), 2.5, (90, 100, 50), hval=200)
    return c.finish(nstrength=2.5, rough=0.5)


def paint_leaf_cluster(seed, w=512, h=512, n=16, base=(70, 112, 36)):
    """Twig with ovate serrated leaves (alder-like), twig from bottom center up."""
    rng = np.random.default_rng(seed)
    c = Card(w, h)
    c.line((0.5, 0.98), (0.52, 0.3), 2.0, (85, 75, 55), hval=150)
    for k in range(n):
        t = 0.15 + 0.85 * k / n
        bx, by = 0.5 + 0.02 * t, 0.98 - 0.68 * t
        ang = math.radians(-90 + rng.uniform(-95, 95))
        L = rng.uniform(0.16, 0.26)
        ex, ey = bx + math.cos(ang) * L, by + math.sin(ang) * L
        ex, ey = min(max(ex, 0.08), 0.92), min(max(ey, 0.06), 0.95)
        dx, dy = ex - bx, ey - by
        nx, ny = -dy, dx
        ln = math.hypot(nx, ny) or 1
        nx, ny = nx / ln, ny / ln
        Wd = L * rng.uniform(0.32, 0.42)
        left, right = [], []
        for j in range(21):
            s = j / 20
            prof = math.sin(math.pi * s ** 0.8) * (1 + 0.06 * math.sin(s * 60))
            px, py = bx + dx * s, by + dy * s
            left.append((px + nx * Wd * prof * 0.5, py + ny * Wd * prof * 0.5))
            right.append((px - nx * Wd * prof * 0.5, py - ny * Wd * prof * 0.5))
        col = np.array(base) * rng.uniform(0.8, 1.2)
        c.poly(left + right[::-1], col, hval=150 + 50 * rng.uniform())
        c.line((bx, by), (ex, ey), 0.9, col * 1.3, hval=205)
    return c.finish(nstrength=2.5, rough=0.5)


def paint_bark(seed, kind, w=512, h=1024):
    """Tileable bark (u around trunk, v up). kind: furrowed (hemlock/spruce) | smooth (alder)."""
    yy, xx = np.mgrid[0:h, 0:w]
    if kind == "furrowed":
        n1 = fbm_periodic(h, 1.3, seed, lo=3, m=w)
        n2 = fbm_periodic(h, 0.8, seed + 1, lo=12, m=w)
        # vertical ridges warped by noise, broken into plates
        ridge = 0.5 + 0.5 * np.sin(xx / w * 2 * math.pi * 9 + 7 * n1)
        plates = 0.5 + 0.5 * np.sin(yy / h * 2 * math.pi * 14 + 5 * n2 + 3 * ridge)
        hgt = ridge ** 1.5 * (0.6 + 0.4 * plates) + 0.15 * n2
        hgt = (hgt - hgt.min()) / (hgt.max() - hgt.min())
        base = srgb_to_lin([92, 72, 58])
        deep = srgb_to_lin([30, 22, 18])
        lich = srgb_to_lin([95, 105, 78])
        alb = deep[None, None] * (1 - hgt[..., None]) + base[None, None] * hgt[..., None]
        lm = np.clip((fbm_periodic(h, 1.2, seed + 5, lo=3, m=w) - 0.62) * 5, 0, 1) * hgt
        alb = alb * (1 - lm[..., None]) + lich[None, None] * lm[..., None]
        alb *= (0.85 + 0.3 * n2)[..., None]
        rough = 0.85 + 0.12 * (1 - hgt)
    else:
        n1 = fbm_periodic(h, 1.5, seed, lo=2, m=w)
        n2 = fbm_periodic(h, 0.9, seed + 1, lo=10, m=w)
        lent = (np.sin(yy / h * 2 * math.pi * 30 + 3 * n1) > 0.96) * (n2 > 0.5)
        hgt = 0.5 + 0.3 * n1 - 0.3 * lent
        base = srgb_to_lin([150, 148, 136])
        dark = srgb_to_lin([70, 72, 62])
        lich = srgb_to_lin([175, 180, 160])
        alb = dark[None, None] * (1 - n1[..., None]) + base[None, None] * n1[..., None]
        lm = np.clip((n2 - 0.55) * 4, 0, 1)
        alb = alb * (1 - lm[..., None]) + lich[None, None] * lm[..., None]
        rough = 0.7 + 0.2 * n2
    srgb = np.clip(alb, 0, 1) ** (1 / 2.2)
    rgba = np.concatenate([(srgb * 255 + 0.5).astype(np.uint8), np.full((h, w, 1), 255, np.uint8)], -1)
    orm = np.stack([0.5 + 0.5 * hgt, rough, np.zeros_like(hgt)], -1)
    return rgba, normal_map(hgt, 9.0), (orm * 255 + 0.5).astype(np.uint8)


# ---------------------------------------------------------------- mesh builder + glb writer


class MeshPart:
    def __init__(self, name, material):
        self.name, self.material = name, material
        self.P, self.N, self.UV, self.C, self.I = [], [], [], [], []
        self.nv = 0

    def add(self, P, N, UV, C, I):
        self.P.append(np.asarray(P, np.float32))
        self.N.append(np.asarray(nrm(N), np.float32))
        self.UV.append(np.asarray(UV, np.float32))
        self.C.append(np.asarray(C, np.float32))
        self.I.append(np.asarray(I, np.uint32) + self.nv)
        self.nv += len(P)

    def arrays(self):
        return (np.concatenate(self.P), np.concatenate(self.N), np.concatenate(self.UV),
                np.concatenate(self.C), np.concatenate(self.I))


def write_glb(path, parts, materials):
    """parts: [MeshPart]; materials: {name: {"rgba","normal","orm": uint8 arrays, "mask", "double", "rough", "factor"}}."""
    blob = bytearray()
    views, accs, images, textures, mats, meshes, nodes = [], [], [], [], [], [], []

    def view(data, target=None):
        while len(blob) % 4:
            blob.append(0)
        v = {"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)}
        if target:
            v["target"] = target
        blob.extend(data)
        views.append(v)
        return len(views) - 1

    def acc(arr, ctype, typ, target, minmax=False):
        a = {"bufferView": view(arr.tobytes(), target), "componentType": ctype, "count": int(arr.shape[0]),
             "type": typ}
        if minmax:
            a["min"] = arr.min(0).tolist()
            a["max"] = arr.max(0).tolist()
        accs.append(a)
        return len(accs) - 1

    def tex(arr, mode):
        images.append({"bufferView": view(png_bytes(arr, mode)), "mimeType": "image/png"})
        textures.append({"source": len(images) - 1, "sampler": 0})
        return len(textures) - 1

    mat_index = {}
    for mname, m in materials.items():
        pbr = {"baseColorTexture": {"index": tex(m["rgba"], "RGBA")},
               "metallicRoughnessTexture": {"index": tex(m["orm"], "RGB")},
               "metallicFactor": 0.0, "roughnessFactor": float(m.get("rough", 1.0)),
               "baseColorFactor": list(m.get("factor", [1, 1, 1, 1]))}
        md = {"name": mname, "pbrMetallicRoughness": pbr, "normalTexture": {"index": tex(m["normal"], "RGB")},
              "doubleSided": bool(m.get("double", False))}
        if m.get("mask"):
            md["alphaMode"] = "MASK"
            md["alphaCutoff"] = 0.5
        mats.append(md)
        mat_index[mname] = len(mats) - 1
    for p in parts:
        P, N, UV, C, I = p.arrays()
        prim = {"attributes": {"POSITION": acc(P, 5126, "VEC3", 34962, True), "NORMAL": acc(N, 5126, "VEC3", 34962),
                               "TEXCOORD_0": acc(UV, 5126, "VEC2", 34962), "COLOR_0": acc(C, 5126, "VEC4", 34962)},
                "indices": acc(I.reshape(-1, 1) if False else I, 5125, "SCALAR", 34963),
                "material": mat_index[p.material], "mode": 4}
        meshes.append({"name": p.name, "primitives": [prim]})
        nodes.append({"name": p.name, "mesh": len(meshes) - 1})
    gltf = {"asset": {"version": "2.0", "generator": "yunreal prompt_to_scene path B veg_gen.py"},
            "scene": 0, "scenes": [{"nodes": list(range(len(nodes)))}], "nodes": nodes, "meshes": meshes,
            "materials": mats, "textures": textures, "images": images,
            "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
            "accessors": accs, "bufferViews": views, "buffers": [{"byteLength": len(blob)}]}
    while len(blob) % 4:
        blob.append(0)
    gltf["buffers"][0]["byteLength"] = len(blob)
    js = json.dumps(gltf, separators=(",", ":")).encode()
    js += b" " * ((4 - len(js) % 4) % 4)
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob)))
        f.write(struct.pack("<II", len(js), 0x4E4F534A) + js)
        f.write(struct.pack("<II", len(blob), 0x004E4942) + bytes(blob))
    tris = sum(len(p.arrays()[4]) // 3 for p in parts)
    return tris


def frame_of(d):
    d = nrm(d)
    up = np.array([0.0, 1.0, 0.0]) if abs(d[1]) < 0.95 else np.array([1.0, 0.0, 0.0])
    s = nrm(np.cross(up, d))
    u = np.cross(d, s)
    return s, u


def tube(part, path, radii, sides, uv_u_rep, v_scale, color, u_off=0.0):
    """Tapered tube along polyline `path` (k x 3), radii per point. color = COLOR_0 per vertex (rgba)."""
    path = np.asarray(path, np.float64)
    k = len(path)
    P, N, UV, C, I = [], [], [], [], []
    vacc = 0.0
    for i in range(k):
        d = path[min(i + 1, k - 1)] - path[max(i - 1, 0)]
        s, u = frame_of(d)
        if i > 0:
            vacc += np.linalg.norm(path[i] - path[i - 1])
        for j in range(sides + 1):
            a = 2 * math.pi * j / sides
            n = s * math.cos(a) + u * math.sin(a)
            P.append(path[i] + n * radii[i])
            N.append(n)
            UV.append((u_off + uv_u_rep * j / sides, -vacc / v_scale))
            C.append(color(i / max(k - 1, 1)) if callable(color) else color)
    for i in range(k - 1):
        for j in range(sides):
            a0 = i * (sides + 1) + j
            b0 = a0 + sides + 1
            I += [a0, a0 + 1, b0, a0 + 1, b0 + 1, b0]
    part.add(P, N, UV, C, I)


def card(part, origin, along, side, length, width, droop, curl, center_axis, normal_bias, color, rng,
         rows=3, uv_rect=(0, 0, 1, 1), flip_u=False):
    """Bent alpha card: base at `origin` (v=1 edge), tip along `along`; spans `side` across.
    droop bends the tip down (m), curl lifts the side edges (V cross-section, m). Normals are blended
    toward the crown's radial direction (center_axis: point on axis) by normal_bias."""
    along, side = nrm(along), nrm(side)
    face = nrm(np.cross(side, along))
    if face[1] < 0:
        face = -face
    u0, v0, u1, v1 = uv_rect
    P, N, UV, C, I = [], [], [], [], []
    cols = 3
    for r in range(rows + 1):
        t = r / rows
        for cidx in range(cols):
            s = cidx / (cols - 1) - 0.5
            p = origin + along * length * t + side * width * s
            p = p + np.array([0, -droop * t * t, 0]) + face * curl * abs(s) * 2
            P.append(p)
            radial = p - np.array([center_axis[0], p[1] - 0.25, center_axis[2]])
            n = nrm(face * (1 - normal_bias) + nrm(radial) * normal_bias)
            N.append(n)
            uu = (0.5 + s) if not flip_u else (0.5 - s)
            UV.append((u0 + (u1 - u0) * uu, v0 + (v1 - v0) * (1 - t)))
            C.append(color(t))
    for r in range(rows):
        for cidx in range(cols - 1):
            a = r * cols + cidx
            b = a + cols
            I += [a, b, a + 1, a + 1, b, b + 1]
    part.add(P, N, UV, C, I)


# ---------------------------------------------------------------- species


def conifer(seed, height, crown_base, crown_radius, n_branches, cards_per_m, card_len, card_w, droop_k, lod):
    """Hemlock / spruce: tapered trunk, branches spiralling up (golden angle), alpha spray cards."""
    rng = np.random.default_rng(seed)
    trunk = MeshPart("trunk", "bark")
    leaves = MeshPart("needles", "needles")
    r0 = 0.012 * height + 0.12
    ys = np.linspace(0, height, 14 if lod == 0 else 7)
    path = np.stack([0.06 * np.sin(ys * 0.21 + seed) * (ys / height), ys, 0.06 * np.cos(ys * 0.17 + seed) * (ys / height)], 1)
    radii = r0 * (1 - ys / height) ** 0.9 + 0.015
    radii[0] *= 1.35  # root flare
    tube(trunk, path, radii, 12 if lod == 0 else 6, 2.0, 2.0, (0, 0, 0.3, 0))
    golden = math.radians(137.5)
    for b in range(n_branches):
        t = (b + rng.uniform(0, 0.8)) / n_branches
        y = crown_base + (height - crown_base - 0.4) * t ** 0.92
        rel = (y - crown_base) / (height - crown_base)
        # crown envelope: widest low, conical top; slightly rounded
        L = crown_radius * ((1 - rel) ** 0.85) * (0.75 + 0.45 * rng.uniform()) + 0.35
        az = b * golden + rng.uniform(-0.3, 0.3)
        dirh = np.array([math.cos(az), 0.0, math.sin(az)])
        pitch = math.radians(rng.uniform(-8, 12) - droop_k * 25 * (1 - rel))
        d = nrm(dirh * math.cos(pitch) + np.array([0, math.sin(pitch), 0]))
        base = np.array([0.0, y, 0.0])
        nseg = 5
        bpath = []
        for i in range(nseg + 1):
            s = i / nseg
            p = base + d * L * s + np.array([0, -droop_k * 0.25 * L * s * s, 0])
            bpath.append(p)
        bpath = np.array(bpath)
        br = 0.022 * (L / crown_radius) + 0.008
        if lod == 0:
            tube(trunk, bpath, np.linspace(br, 0.006, nseg + 1), 4, 1.0, 1.0,
                 lambda s: (0.6 * s, 0.2 * s, (az % 6.28) / 6.28, 0.2))
        phase = (b * 0.618) % 1.0
        ncard = max(1, int(round(L * cards_per_m)))
        for k in range(ncard):
            s = (k + 0.5 + rng.uniform(-0.3, 0.3)) / ncard * 0.85 + 0.15
            p = base + d * L * s + np.array([0, -droop_k * 0.25 * L * s * s, 0])
            side_sign = 1 if (k + b) % 2 else -1
            yaw = math.radians(side_sign * rng.uniform(15, 55))
            sdir, udir = frame_of(d)
            along = nrm(d * math.cos(yaw) + sdir * math.sin(yaw) + np.array([0, rng.uniform(-0.15, 0.25), 0]))
            sideax = nrm(np.cross(np.array([0, 1, 0]), along))
            roll = rng.uniform(-0.6, 0.6) if rng.uniform() < 0.6 else rng.choice([-1, 1]) * rng.uniform(0.9, 1.3)
            sideax = nrm(sideax * math.cos(roll) + np.array([0, 1, 0]) * math.sin(roll))
            sc = (0.75 + 0.35 * (1 - s)) * (0.85 + 0.3 * rng.uniform())
            cl = card_len * sc * (0.7 + 0.5 * (1 - rel))
            cw = card_w * sc * (0.7 + 0.5 * (1 - rel))
            col = lambda tt, s=s, ph=phase: (min(1.0, 0.3 + 0.7 * s), min(1.0, 0.4 + 0.6 * tt), ph, 1.0)
            card(leaves, p, along, sideax, cl, cw, droop=droop_k * 0.18 * cl, curl=0.06 * cw, center_axis=(0, 0, 0),
                 normal_bias=0.55, color=col, rng=rng, rows=3 if lod == 0 else 1,
                 flip_u=bool(rng.uniform() < 0.5))
        # tip spray continuing the branch end
        card(leaves, bpath[-2], d, nrm(np.cross(np.array([0, 1, 0]), d)), card_len * 0.8, card_w * 0.7,
             droop=droop_k * 0.12, curl=0.03, center_axis=(0, 0, 0), normal_bias=0.55,
             color=lambda tt, ph=phase: (1.0, 0.4 + 0.6 * tt, ph, 1.0), rng=rng, rows=2 if lod == 0 else 1)
    # leader: vertical crossed cards at the top
    for a in (0.0, math.pi / 2):
        card(leaves, np.array([0, height - 1.6, 0]), np.array([0, 1, 0]), np.array([math.cos(a), 0, math.sin(a)]),
             1.9, 0.7, droop=0.0, curl=0.0, center_axis=(0, 0, 0), normal_bias=0.3,
             color=lambda tt: (0.5, 0.6, 0.1, 1.0), rng=rng, rows=1)
    return [trunk, leaves]


def broadleaf_tree(seed, height, lod):
    """Alder-like: leaning gray trunk forking into ascending limbs with leaf-cluster cards."""
    rng = np.random.default_rng(seed)
    trunk = MeshPart("trunk", "bark")
    leaves = MeshPart("leaves", "leaves")
    ys = np.linspace(0, height * 0.55, 8)
    lean = np.array([0.25, 0, 0.1])
    path = np.stack([ys * lean[0] * 0.1, ys, ys * lean[2] * 0.1], 1)
    tube(trunk, path, np.linspace(0.22, 0.12, len(ys)), 10 if lod == 0 else 6, 2.0, 1.5, (0, 0, 0.2, 0))
    top = path[-1]
    for b in range(9):
        az = b * 2.4 + rng.uniform(-0.3, 0.3)
        el = math.radians(rng.uniform(40, 70))
        d = nrm([math.cos(az) * math.cos(el), math.sin(el), math.sin(az) * math.cos(el)])
        L = height * rng.uniform(0.35, 0.5)
        start = path[rng.integers(4, len(ys))]
        lp = np.array([start + d * L * s + np.array([0, -0.15 * L * s * s, 0]) for s in np.linspace(0, 1, 5)])
        tube(trunk, lp, np.linspace(0.09, 0.02, 5), 6 if lod == 0 else 4, 1.0, 1.0, lambda s: (0.5 * s, 0.2, b / 9, 0.2))
        n = 42 if lod == 0 else 16
        for k in range(n):
            s = rng.uniform(0.25, 1.0)
            p = start + d * L * s + rng.normal(0, 1.1, 3) * np.array([1, 0.7, 1])
            along = nrm(d + rng.normal(0, 0.6, 3))
            side = nrm(np.cross(np.array([0, 1, 0]), along) + rng.normal(0, 0.3, 3))
            sz = rng.uniform(1.6, 2.6) * (1.0 if lod == 0 else 1.35)
            card(leaves, p, along, side, sz, sz, droop=0.25 * sz, curl=0.1, center_axis=(top[0], 0, top[2]),
                 normal_bias=0.6, color=lambda tt, ph=b / 9: (0.8, 0.5 + 0.5 * tt, ph, 1.0), rng=rng,
                 rows=2 if lod == 0 else 1)
    return [trunk, leaves]


def fern(seed, n_fronds=14):
    rng = np.random.default_rng(seed)
    part = MeshPart("fronds", "frond")
    for i in range(n_fronds):
        az = 2 * math.pi * i / n_fronds + rng.uniform(-0.2, 0.2)
        L = rng.uniform(0.75, 1.15)
        el = math.radians(rng.uniform(45, 75))
        d = np.array([math.cos(az) * math.cos(el), math.sin(el), math.sin(az) * math.cos(el)])
        side = nrm(np.array([-math.sin(az), 0, math.cos(az)]) + np.array([0, rng.uniform(-0.3, 0.3), 0]))
        card(part, np.array([0, 0.02, 0]), d, side, L, L * 0.28, droop=L * rng.uniform(0.35, 0.55), curl=0.03,
             center_axis=(0, 0, 0), normal_bias=0.35, color=lambda tt, ph=i / n_fronds: (0.3 * tt, tt, ph, 1.0),
             rng=rng, rows=5)
    return [part]


def shrub(seed, n_stems=6):
    """Devil's club-like: a few leaning stems carrying big palmate leaves held flat near the top."""
    rng = np.random.default_rng(seed)
    stems = MeshPart("stems", "bark")
    leaves = MeshPart("leaves", "leaf")
    for i in range(n_stems):
        az = rng.uniform(0, 2 * math.pi)
        lean = rng.uniform(0.15, 0.5)
        H = rng.uniform(0.3, 0.75)
        top = np.array([math.cos(az) * lean * H, H, math.sin(az) * lean * H])
        sp = np.array([top * s for s in np.linspace(0, 1, 4)])
        tube(stems, sp, np.linspace(0.025, 0.012, 4), 5, 1.0, 1.0, lambda s: (0.3 * s, 0.2, i / n_stems, 0.2))
        for k in range(rng.integers(4, 8)):
            a2 = rng.uniform(0, 2 * math.pi)
            dirl = nrm([math.cos(a2), rng.uniform(-0.35, 0.2), math.sin(a2)])
            sz = rng.uniform(0.35, 0.6)
            p = top * rng.uniform(0.45, 1.0) - dirl * 0.05
            side = nrm(np.cross(np.array([0, 1, 0]), dirl))
            card(leaves, p, dirl, side, sz, sz, droop=0.08 * sz, curl=0.04 * sz, center_axis=(0, 0, 0),
                 normal_bias=0.25, color=lambda tt, ph=i / n_stems: (0.6, 0.8 * tt + 0.2, ph, 1.0), rng=rng, rows=2)
    return [stems, leaves]


# ---------------------------------------------------------------- driver


def build_vegetation(mesh_dir, tex_dir):
    os.makedirs(mesh_dir, exist_ok=True)
    os.makedirs(tex_dir, exist_ok=True)
    info = {}
    hem = paint_conifer_spray(11, kind="hemlock")
    spr = paint_conifer_spray(12, kind="spruce")
    bark_f = paint_bark(21, "furrowed")
    bark_s = paint_bark(22, "smooth")
    frond = paint_fern_frond(31)
    palm = paint_broadleaf(41)
    cluster = paint_leaf_cluster(51)
    # also keep the card textures as files (inspection, reuse by yun.mat overrides)
    for nm_, (rgba, nmap, orm) in {"spray_hemlock": hem, "spray_spruce": spr, "bark_conifer": bark_f,
                                   "bark_alder": bark_s, "fern_frond": frond, "leaf_palmate": palm,
                                   "leaf_cluster": cluster}.items():
        Image.fromarray(rgba, "RGBA").save(os.path.join(tex_dir, f"{nm_}_albedo.png"))
        Image.fromarray(nmap, "RGB").save(os.path.join(tex_dir, f"{nm_}_normal.png"))
        Image.fromarray(orm, "RGB").save(os.path.join(tex_dir, f"{nm_}_orm.png"))

    def M(t, mask, double, rough=1.0, factor=(1, 1, 1, 1)):
        return {"rgba": t[0], "normal": t[1], "orm": t[2], "mask": mask, "double": double, "rough": rough,
                "factor": factor}

    specs = {
        "hemlock": dict(seed=101, height=27.0, crown_base=2.5, crown_radius=5.8, cards_per_m=4.2, card_len=1.6,
                        card_w=1.05, droop_k=1.0, tex=hem),
        "spruce": dict(seed=202, height=24.0, crown_base=1.8, crown_radius=4.8, cards_per_m=4.4, card_len=1.35,
                       card_w=0.9, droop_k=0.45, tex=spr),
    }
    for name, sp in specs.items():
        tex = sp.pop("tex")
        for lod, nb in ((0, 170), (1, 100)):
            sp1 = dict(sp)
            if lod == 1:  # fewer, bigger cards keep the crown density
                sp1.update(card_len=sp["card_len"] * 1.6, card_w=sp["card_w"] * 1.6, cards_per_m=sp["cards_per_m"] * 0.85)
            parts = conifer(n_branches=nb, lod=lod, **sp1)
            mats = {"bark": M(bark_f, False, False), "needles": M(tex, True, True)}
            tris = write_glb(os.path.join(mesh_dir, f"{name}{'_lod1' if lod else ''}.glb"), parts, mats)
            info[f"{name}_lod{lod}_tris"] = tris
    for lod in (0, 1):
        parts = broadleaf_tree(303, 15.0, lod)
        tris = write_glb(os.path.join(mesh_dir, f"alder{'_lod1' if lod else ''}.glb"), parts,
                         {"bark": M(bark_s, False, False), "leaves": M(cluster, True, True)})
        info[f"alder_lod{lod}_tris"] = tris
    info["fern_tris"] = write_glb(os.path.join(mesh_dir, "fern_b.glb"), fern(404), {"frond": M(frond, True, True)})
    info["shrub_tris"] = write_glb(os.path.join(mesh_dir, "shrub_b.glb"), shrub(505),
                                   {"bark": M(bark_f, False, False), "leaf": M(palm, True, True)})
    return info


if __name__ == "__main__":
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    print(json.dumps(build_vegetation(os.path.join(here, "meshes"), os.path.join(here, "textures")), indent=1))
