"""Portraits + fitted head -> maps of the skin in the texture square: ln melanin, ln blood, light left over, fine detail, lip, iris.
usage: python skin_maps.py <shape folder> <nobody checkout> <views.json> <fit .npz> <out .npz> [picture]
Only the generated portraits are read. Shading is taken out with second-order spherical harmonics per picture; the overall
brightness of skin cannot be read from a picture of unknown exposure, so its median is set to ANCHOR_L (CIE L* of light East Asian skin)."""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

from head_mesh import Camera, Shape, raster, smooth, tri_normals, unit
from skin_model import Skin, lab, linear, srgb

N = 2048  # texels over 400 mm
MM = 400 / N
ANCHOR_L = 66.0
blur = ndimage.gaussian_filter


def harmonics(n):
    x, y, z = n[..., 0], n[..., 1], n[..., 2]
    return np.stack([np.ones_like(x), x, y, z, x * y, y * z, x * z, x * x - y * y, 3 * z * z - 1], -1)


def blurred(a, w, s):
    """Gaussian mean of `a` that only counts texels of weight w."""
    k = blur(w, s)
    b = np.stack([blur(a[..., i] * w, s) for i in range(a.shape[-1])], -1) if a.ndim == 3 else blur(a * w, s)
    return b / np.maximum(k, 1e-6)[(...,) + (None,) * (a.ndim - 2)], k


def fill(a, w, sizes):
    """Fills texels of low weight from ever wider means."""
    out, have = a * w[..., None], w.copy()
    for s in sizes:
        b, k = blurred(a, w, s)
        t = (1 - have) * np.clip(k * 6, 0, 1)
        out += b * t[..., None]
        have += t
    mean = (a * w[..., None]).sum((0, 1)) / w.sum()
    return out + mean * (1 - have[..., None])


class Square:
    """The mesh drawn in the texture square: place, normal, mirrored texel."""

    def __init__(self, shape, X):
        uv = np.stack([shape.uv[:, 0] * N, (1 - shape.uv[:, 1]) * N], 1)
        hit, bary = raster(uv, np.ones(len(uv)), shape.drawn, (N, N))
        if (hit >= 0).mean() < 0.2:
            hit, bary = raster(uv, np.ones(len(uv)), shape.drawn[:, [0, 2, 1]], (N, N))
            bary = bary[..., [0, 2, 1]]
        hit, bary = hit[::-1], bary[::-1]  # row 0 is v = 0
        self.on = hit >= 0
        t = shape.tris[np.maximum(hit, 0)]
        mix = lambda v: (v[t] * bary[..., None]).sum(2)  # noqa: E731
        self.place, self.normal = mix(X), unit(mix(tri_normals(X, shape.tris)))
        part = shape.part
        weld_uv = shape.uv[shape.first]
        self.mirror = mix(weld_uv[shape.mirror[3]]) * N - 0.5
        near = lambda f: mix(np.array([f(p) for p in part], float)[:, None])[..., 0]  # noqa: E731
        self.inside = near(lambda p: p.endswith("/ic") or p in ("goz/I1", "goz/I2", "goz/S") or p.startswith("delik"))
        self.ear = near(lambda p: p.startswith("kulak"))
        self.curve = lambda name: shape.uv[np.array(shape.info["curves"][name])] * 400  # numbered as drawn vertices

    def flip(self, a):
        at = [self.mirror[..., 1], self.mirror[..., 0]]
        if a.ndim == 2:
            return ndimage.map_coordinates(a, at, order=1, mode="nearest")
        return np.stack([ndimage.map_coordinates(a[..., k], at, order=1, mode="nearest") for k in range(a.shape[-1])], -1)


def to_curve(p):
    """Distance in mm of every texel to a line of points."""
    m = np.ones((N, N), bool)
    q = np.concatenate([np.linspace(a, b, 24) for a, b in zip(p[:-1], p[1:])]) / MM
    m[np.clip(q[:, 1].astype(int), 0, N - 1), np.clip(q[:, 0].astype(int), 0, N - 1)] = False
    return ndimage.distance_transform_edt(m) * MM


def inside_loop(points):
    from matplotlib.path import Path as Loop
    g = (np.indices((N, N))[::-1].reshape(2, -1).T + 0.5) * MM
    return Loop(points).contains_points(g).reshape(N, N)


def sample(d, folder, shape, X, sq, cam):
    """Colour (linear) of one picture in the square and how well each texel is seen."""
    im = linear(np.asarray(Image.open(folder / d["image"]).convert("RGB")) / 255.0)
    s = im.shape[1] / cam.size[0]
    cam = cam.scaled(s)
    uv, z = cam.project(X)
    hit, bary = raster(uv, z, shape.tris, cam.size)
    depth = np.where(hit >= 0, 1 / np.maximum((bary / z[shape.tris[np.maximum(hit, 0)]]).sum(-1), 1e-9), 1e9)
    lum = im @ [0.2126, 0.7152, 0.0722]
    skin = np.median(lum[hit >= 0][lum[hit >= 0] > 0.15])
    dark = ndimage.binary_opening(blur(lum, 0.7 * s) < 0.32 * skin, iterations=max(1, round(1.2 * s)))
    hair = blur(ndimage.binary_dilation(dark, iterations=round(4 * s)).astype(float), 1.5 * s)
    p, zz = cam.project(sq.place.reshape(-1, 3))
    at = [p[:, 1] - 0.5, p[:, 0] - 0.5]
    get = lambda a, o=1: ndimage.map_coordinates(a, at, order=o, mode="nearest").reshape(N, N)  # noqa: E731
    far = get(ndimage.minimum_filter(depth, 3), 0)
    c = (unit(cam.eye - sq.place) * sq.normal).sum(-1)
    see = sq.on * smooth(0.12, 0.45, c) * (zz.reshape(N, N) < far + 2.0) * (1 - np.clip(1.6 * get(hair), 0, 1))
    return np.stack([get(im[..., k], 3) for k in range(3)], -1).clip(1e-4), see * (1 - np.clip(sq.inside, 0, 1)), c * s


def iris_colour(d, folder, cam, eyes):
    """Mean linear colour of the iris rings, of the white of the eye and the size of the pupil, from the frontal picture."""
    im = linear(np.asarray(Image.open(folder / d["image"]).convert("RGB")) / 255.0)
    cam = cam.scaled(im.shape[1] / cam.size[0])
    rings, white = [], []
    for e in eyes:
        c, z = cam.project((e + [0, 0, 10.4])[None])
        r = np.hypot(*(np.indices(im.shape[:2])[::-1] + 0.5 - c[0][:, None, None])) * z[0] / cam.f
        dy = (np.indices(im.shape[:2])[0] + 0.5 - c[0, 1]) * z[0] / cam.f
        lum = im.mean(-1)
        rings.append([np.median(im[(r > a) & (r <= b) & (dy > -0.5) & (dy < 3.5) & (lum < 0.3)], 0) for a, b in ((0, 1.2), (2.4, 3.4), (3.4, 4.4), (4.4, 5.3), (5.3, 6.0))])
        w = im[(r > 6.8) & (r < 9) & (np.abs(dy) < 2.2)]
        white.append(np.median(w[w.mean(1) > np.quantile(w.mean(1), 0.6)], 0))
    return np.mean(rings, 0), np.mean(white, 0)


def main():
    folder, checkout, cfg, fit, out = map(Path, sys.argv[1:6])
    views = json.loads(cfg.read_text(encoding="utf-8"))["views"]
    shape, d = Shape(folder), np.load(fit)
    X, cams = d["X"], {k: Camera.from_json(v) for k, v in json.loads(str(d["cams"])).items()}
    sq, skin = Square(shape, X), Skin(checkout)
    lips = inside_loop(np.concatenate([sq.curve("dudak_ust_sinir"), sq.curve("dudak_alt_sinir")[::-1]]))
    lip_far = ndimage.distance_transform_edt(~lips) * MM
    brow = np.minimum(to_curve(sq.curve("kas_L")), to_curve(sq.curve("kas_R")))
    lash = np.min([to_curve(sq.curve(f"kapak_{a}_on_{s}")) for a in ("ust", "alt") for s in "LR"], 0)
    clean = smooth(4.5, 7.5, brow) * smooth(0.6, 1.8, lash)
    print("square: %.0f %% covered" % (100 * sq.on.mean()))

    # shading of each picture: ln I = ln (H(n) . c) + ln albedo, albedo taken as one colour here
    colour, weight, facing = [], [], []
    for v in views:
        c, w, f = sample(v, cfg.parent, shape, X, sq, cams[v["name"]])
        w = w * clean
        use = (w > 0.5) & (lip_far > 2) & (sq.ear < 0.1)
        at = np.flatnonzero(use)[::17]
        H, I = harmonics(sq.normal.reshape(-1, 3)[at]), c.reshape(-1, 3)[at]
        k, coef = w.reshape(-1)[at], None
        for _ in range(12):
            A = H * k[:, None]
            coef = np.linalg.solve(A.T @ H + 1e-3 * len(at) * np.diag([0] + [1] * 8), A.T @ I)
            r = np.log(np.maximum(H @ coef, 0.02)) - np.log(I)
            e = r.mean(1)
            k = w.reshape(-1)[at] / (1 + np.where(e < 0, (e / 0.07) ** 2, (e / 0.16) ** 2)) ** 1.5  # highlights are left out sooner than shadows
        shade = np.maximum(harmonics(sq.normal) @ coef, 0.03)
        print(v["name"], "shading residual %.3f, seen %.1f %%" % (np.sqrt((k * e * e).sum() / k.sum()), 100 * (w > 0.3).mean()))
        tone = coef[0] / coef[0].mean()  # colour of the light and of the skin together: stays in the albedo
        colour.append(np.log(c) - np.log(shade / tone))
        weight.append(w * v.get("weight", 1.0) * np.clip(f, 0, 3) ** 2)
        facing.append(coef)

    # one map: smooth part averaged, fine part from the picture that sees the place best
    W = np.stack(weight)
    seen = np.clip(W.max(0) * 2, 0, 1)
    pick = np.argmax(np.stack([blur(w, 6) for w in W]), 0)
    own = np.stack([blur((pick == i).astype(float), 3) * (w > 0.02) for i, w in enumerate(W)])
    own /= np.maximum(own.sum(0), 1e-6)
    low, fine = 0, 0
    for i in range(1, len(views)):  # every generated picture has its own white balance: bring them to the first
        both = np.sqrt(W[0] * W[i]) * (lip_far > 2)
        shift = np.array([np.median((colour[0] - colour[i])[..., k][both > 0.15]) for k in range(3)])
        print(views[i]["name"], "against the first picture", shift.round(3), "over", int((both > 0.15).sum()), "texels")
        colour[i] = colour[i] + shift
    for c, w, o in zip(colour, W, own):
        soft, k = blurred(c, (w > 0.02).astype(float), 2.2 / MM)  # whole moles belong to the fine part: the pictures do not agree on them
        low = low + soft * (w * (k > 0.02))[..., None]
        fine = fine + (c - soft) * (o * smooth(0.3, 0.9, k))[..., None]
    low = low / np.maximum(W.sum(0), 1e-6)[..., None]

    # brightness and colour of the whole skin
    face = (seen > 0.8) & (lip_far > 3) & (sq.ear < 0.1) & (sq.place[..., 1] > -100)
    level = low.mean(-1)
    a, b = np.quantile(level[face], [0.15, 0.55])  # between the shadows and the highlights
    mid = np.median(low[face & (level > a) & (level < b)], 0)
    target = np.exp(mid - mid.mean())
    for _ in range(30):
        target *= np.exp((ANCHOR_L - lab(target)[0]) * 0.03)
    light, p0 = skin.invert(np.log(target), [np.log(0.012), np.log(0.02)], 0.25, 1.0)
    low += np.log(target) - mid - light
    print("skin L* a* b* %s -> melanin %.4f blood %.4f, light %.3f" % (lab(target).round(1), *np.exp(p0), light))

    # smooth pigment; too bright and pale is gloss, much too dark is a shadow: both only lower the trust in a texel
    s = 4
    small = low[s // 2::s, s // 2::s]
    lipd = lips[s // 2::s, s // 2::s]
    light, p = skin.invert(small, p0, 0.16, np.array(0.45), noise=0.02)
    lt2, pl = skin.invert(small, p0 + [0.0, 0.9], 0.12, np.array(0.9), noise=0.02)
    soft_lip = smooth(1.2, -0.6, (lip_far - ndimage.distance_transform_edt(lips) * MM)[s // 2::s, s // 2::s])[..., None]
    p = p * (1 - soft_lip) + pl * soft_lip
    trust = seen[s // 2::s, s // 2::s] * np.exp(-(np.maximum(light - 0.02, 0) / 0.12) ** 2) * np.exp(-(np.minimum(light + 0.05, 0) / 0.35) ** 2)
    bright = small.mean(-1) - np.log(target).mean()
    trust *= np.exp(-(np.maximum(bright - 0.03, 0) / 0.08) ** 2)
    pale = (mid[0] - mid[2]) - (small[..., 0] - small[..., 2])  # gloss washes the colour out even where the shading model has swallowed its brightness
    trust *= np.exp(-(np.maximum(pale - 0.08, 0) / 0.10) ** 2)
    trust = np.where(lipd, seen[s // 2::s, s // 2::s], trust)
    half = lambda a: a[s // 2::s, s // 2::s]  # noqa: E731
    flip = lambda a: ndimage.zoom(a, s, order=1)  # noqa: E731
    big_t, big_p = flip(trust), np.stack([flip(p[..., k]) for k in range(2)], -1)
    mt, mp = half(sq.flip(big_t)) * 0.6, np.stack([half(sq.flip(big_p[..., k])) for k in range(2)], -1)
    t = np.maximum(mt - trust, 0)
    total = trust + t
    p = (p * trust[..., None] + mp * t[..., None]) / np.maximum(total, 1e-6)[..., None]
    outside = ~lipd
    q = fill(p, total * outside, [2, 4, 8, 16, 32, 64])
    pig = q * (1 - soft_lip) + fill(p, total * lipd, [2, 4, 8, 16]) * soft_lip
    pig = np.stack([blur(pig[..., k], 0.8) for k in range(2)], -1)

    # fine part: grey change is relief or gloss, the rest pigment (linear at the mean skin)
    J = np.concatenate([np.ones((3, 1)), skin.log(p0)[1]], 1)
    P = np.linalg.solve(J.T @ J / 0.012 ** 2 + np.diag([1 / 0.09 ** 2, 1 / 0.10 ** 2, 1 / 0.10 ** 2]), J.T / 0.012 ** 2)
    parts = fine @ P.T
    trust_fine = np.clip(W.max(0) * 1.5, 0, 1)

    lip_mid = np.median(p[lipd & (trust > 0.3)], 0)
    front = views[0]
    rings, white = iris_colour(front, cfg.parent, cams[front["name"]], d["eyes"])
    np.savez_compressed(out, pigment=pig.astype("f4"), light=light.astype("f4"), trust=total.astype("f4"), base=p0, lip=lip_mid,
                        fine=parts.astype("f4"), seen=trust_fine.astype("f4"), view=pick.astype("u1"), place=sq.place.astype("f4")[::2, ::2], on=sq.on,
                        ear=sq.ear.astype("f4")[::2, ::2], lips=lips, brow=brow.astype("f4"), lash=lash.astype("f4"), rings=rings, white=white,
                        shading=np.stack(facing), normal=sq.normal.astype("f4")[::2, ::2])
    print("lip melanin %.4f blood %.4f; iris rings\n%s\nwhite %s" % (*np.exp(lip_mid), rings.round(4), white.round(3)))
    print("spread of ln melanin, ln blood on the face: %s; fine relief light %.4f, melanin %.4f, blood %.4f" % (
        pig[half(face)].std(0).round(3), *parts[face].std(0)))
    if len(sys.argv) > 6:
        see = lambda a: (np.clip(a, 0, 1)[::-1] * 255).astype("u1")  # noqa: E731
        c1 = srgb(np.exp(low)[1::2, 1::2] * (seen[1::2, 1::2, None] > 0.05))
        c2 = np.repeat(np.repeat(srgb(np.exp(skin.log(pig)[0])), 2, 0), 2, 1)
        c3 = np.repeat(np.repeat(np.repeat((0.5 + light * 1.5)[..., None], 3, 2), 2, 0), 2, 1)
        c4 = 0.5 + 3 * parts[1::2, 1::2]
        Image.fromarray(np.concatenate([np.concatenate([see(c1), see(c2)], 1), np.concatenate([see(c3), see(c4)], 1)])).save(sys.argv[6])


if __name__ == "__main__":
    main()
