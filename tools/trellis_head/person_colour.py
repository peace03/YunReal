"""Colour of a person from a front picture and two profiles: skin, lips, marks, iris, neckline of a light shirt.

usage: python -I person_colour.py <gnm_head.npz> <mp_gnm.npz> <uv .npz> <refined .npz> <views folder> <views.json> <nobody checkout> <source.yhuman>
                                  <skin tables .npz> <settings .npz> <out skin .npz> <out settings .npz> [picture]
The pictures are laid over the texture square with the cameras of the registration. Their light is taken out with second-order spherical
harmonics, what is left is split into melanin and blood with the two-layer skin model of the renderer (portrait_extract/skin_model.py)
and written where the map generator reads colour: learned_grids 0 (mean) and skin_colour_fields 4 (everything else, 0.8 mm).
How bright skin is cannot be read from a picture of unknown exposure: LIGHTNESS is a design value. The grey backdrop gives the white balance.
Colour strokes, spots and short-hair roots of the source person go. Local tool: everything it writes except design values is local data.
"""
import json
import os
import sys

import numpy as np
import torch
from PIL import Image, ImageDraw
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "mv_recon"), os.path.join(HERE, "..", "nobody_port"), os.path.join(HERE, "..", "portrait_extract")]
import cameras  # noqa: E402
import raster  # noqa: E402
import yrnb  # noqa: E402
from pack_gnm import Target  # noqa: E402
from portrait_view import LIDS  # noqa: E402
from skin_maps import blurred, fill, harmonics, smooth  # noqa: E402
from skin_model import Skin, lab, linear, srgb  # noqa: E402

N = 512
HAIR, SKIN, CLOTH = 1, 2, 3
LIGHTNESS = 70.0  # CIE L* of fair East Asian skin (design value)
CLOTH_TONE = 0.80  # reflectance of the white shirt (design value)
NOSE = [2, 97, 98, 326, 327, 48, 278]  # below the nose and its wings
LIP_OUT = [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 409, 270, 269, 267, 0, 37, 39, 40, 185]
LIP_IN = [78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 415, 310, 311, 312, 13, 82, 81, 80, 191]
blur = ndimage.gaussian_filter


def half(a):
    return np.ascontiguousarray(a.astype(np.float16)).view(np.uint16)


def square(t, x, triangles=None):
    """Place (camera frame, m) and smooth normal of every texel."""
    tri = triangles if triangles is not None else np.concatenate([t.uv_quads[:, [0, 1, 2]], t.uv_quads[:, [0, 2, 3]]])
    xt, wt = torch.tensor(x, dtype=torch.float32).cuda(), torch.tensor(t.weld[tri]).cuda()
    n = raster.vertex_normals(xt, wt)
    xy = torch.tensor(t.uv * N, dtype=torch.float32).cuda()
    z = torch.ones(len(xy)).cuda()
    hit = raster.rasterize(xy, z, torch.tensor(tri).cuda(), N, N)
    cell, _, b = raster.pixels(hit, xy, z, torch.tensor(tri).cuda())
    k = wt[hit[cell[:, 0], cell[:, 1]]]
    place, normal = torch.zeros(N, N, 3).cuda(), torch.zeros(N, N, 3).cuda()
    place[cell[:, 0], cell[:, 1]] = (xt[k] * b[..., None]).sum(1)
    normal[cell[:, 0], cell[:, 1]] = torch.nn.functional.normalize((n[k] * b[..., None]).sum(1), dim=1)
    return place.cpu().numpy().astype(float), normal.cpu().numpy().astype(float), (hit >= 0).cpu().numpy(), xt, wt


def white_balance(im, kind):
    """Gain per channel that makes the backdrop grey."""
    far = ndimage.binary_erosion(kind == 0, iterations=12)
    if not far.any():
        raise ValueError("no clear background for white balance")
    c = np.median(im[far], 0)
    if np.any(c < 1e-4):
        raise ValueError("background is too dark for white balance")
    return c.mean() / c


def sample(image, view, cam, place, normal, on, xt, tris, *, exclude_lips=False):
    im = linear(np.asarray(Image.open(image).convert("RGB")) / 255.0)
    kind = view["kind"]
    im = im * white_balance(im, kind)
    h, w = kind.shape
    c = torch.tensor(cam, dtype=torch.float32).cuda()
    xy, z = cameras.project(c, xt, (w, h))
    hit = raster.rasterize(xy, z, tris, h, w)
    depth = torch.full(hit.shape, 9.0).cuda()
    cell, t, b = raster.pixels(hit, xy, z, tris)
    depth[cell[:, 0], cell[:, 1]] = raster.interpolate(z[:, None], t, b)[:, 0]
    px, far = (a.cpu().numpy() for a in cameras.project(c, torch.tensor(place.reshape(-1, 3), dtype=torch.float32).cuda(), (w, h)))
    at = [px[:, 1] - 0.5, px[:, 0] - 0.5]
    get = lambda a, o=1: ndimage.map_coordinates(a, at, order=o, mode="nearest").reshape(N, N)  # noqa: E731
    clear = np.ones((h, w))
    lm = view["landmarks"][:, :2]
    mask = Image.new("L", (w, h))
    for ring in (LIDS[:16], LIDS[16:]):
        ImageDraw.Draw(mask).polygon([tuple(p) for p in lm[ring]], fill=255)
    clear[ndimage.binary_dilation(np.asarray(mask) > 0, iterations=4)] = 0  # eyes and lashes
    brow = Image.new("L", (w, h))
    for ids in (cameras.BROW[:10], cameras.BROW[10:]):
        p = lm[ids]
        p = np.concatenate([p[:5], p[9:4:-1]])
        ImageDraw.Draw(brow).polygon([tuple(q) for q in p], fill=255)
    clear[ndimage.binary_dilation(np.asarray(brow) > 0, iterations=4)] = 0
    skin = ndimage.binary_erosion(kind == SKIN, iterations=3)
    lum = blur(im.mean(-1), 0.6)
    usual = ndimage.percentile_filter(lum[::2, ::2], 60, size=15)
    usual = np.kron(usual, np.ones((2, 2)))[:h, :w]
    lip = Image.new("L", (w, h))
    ImageDraw.Draw(lip).polygon([tuple(p) for p in lm[LIP_OUT]], fill=255)
    lip = ndimage.binary_dilation(np.asarray(lip) > 0, iterations=2)
    if exclude_lips:
        clear[lip] = 0
    strand = (lum < 0.62 * usual) & ~lip  # single hairs over the skin; a mole is smaller than what the opening keeps
    strand = ndimage.binary_dilation(ndimage.binary_opening(strand, np.ones((3, 1))) | ndimage.binary_opening(strand, np.ones((7, 1))), iterations=1)
    clear[strand & ~ndimage.binary_erosion(kind == SKIN, iterations=14)] = 0
    eye = -cam[3:6] @ (cameras.FLIP.cpu().numpy() @ cameras.rotation(torch.tensor(cam[:3], dtype=cameras.D).cuda()).cpu().numpy())
    ray = eye - place
    facing = (ray / np.linalg.norm(ray, axis=-1, keepdims=True) * normal).sum(-1)
    inside = ((px > 2) & (px < [w - 3, h - 3])).all(1).reshape(N, N)
    near = far.reshape(N, N) < get(ndimage.maximum_filter(depth.cpu().numpy(), 3), 0) + 0.003
    seen = on * inside * near * smooth(0.15, 0.5, facing) * get((skin * clear).astype(float))
    return np.stack([get(im[..., k], 3) for k in range(3)], -1).clip(1e-4), np.clip(seen, 0, 1), get(kind.astype(float), 0) * (on & inside & near & (facing > 0.1)), im


def delight(c, w, normal, lip):
    """ln colour without the shape of the light; the colour of the light stays."""
    at = np.flatnonzero((w > 0.6) & ~lip)[::3]
    H, I = harmonics(normal.reshape(-1, 3)[at]), c.reshape(-1, 3)[at]
    k, coef = w.reshape(-1)[at], None
    for _ in range(14):
        A = H * k[:, None]
        coef = np.linalg.solve(A.T @ H + 2e-3 * len(at) * np.diag([0] + [1] * 8), A.T @ I)
        e = (np.log(np.maximum(H @ coef, 0.02)) - np.log(I)).mean(1)
        k = w.reshape(-1)[at] / (1 + np.where(e < 0, (e / 0.07) ** 2, (e / 0.16) ** 2)) ** 1.5
    shade = np.maximum(harmonics(normal) @ coef, 0.03)
    print("  light left in the picture: %.3f" % np.sqrt((k * e * e).sum() / k.sum()))
    return np.log(c) - np.log(shade / (coef[0] / coef[0].mean()))


def neckline(kinds, old):
    """Upper edge of the cloth for 32 steps of u: from the front picture, and from the profiles where hair hangs over the shoulders in it."""
    told = [np.isin(k, (SKIN, CLOTH)) for k in kinds]
    shown = np.where(told[0], kinds[0], np.maximum.reduce([k * t for k, t in zip(kinds[1:], told[1:])]))
    cloth, skin = shown == CLOTH, shown == SKIN
    v = (np.arange(N) + 0.5) / N
    line = np.full(32, np.nan)
    for i in range(32):
        col = slice(i * N // 32, (i + 1) * N // 32)
        c, s = cloth[:, col].sum(1), skin[:, col].sum(1)
        if c.sum() < 6:
            continue
        cut = np.array([c[:j].sum() + s[j:].sum() for j in range(0, N, 2)])  # cloth lies at small v
        line[i] = v[min(2 * int(cut.argmax()), N - 1)]
    ok = np.isfinite(line)
    if ok.sum() < 4:
        return old
    line = np.interp(np.arange(-32, 64), np.concatenate([np.nonzero(ok)[0] + 32 * k for k in (-1, 0, 1)]), np.tile(line[ok], 3))
    return ndimage.gaussian_filter1d(ndimage.median_filter(line, 3), 1.0)[32:64]


def iris_gain(im, lm, colour):
    """Scales the rings of the iris maps to the rings of the picture, measured against the white of the eye (taken as 0.6)."""
    y, x = np.indices(im.shape[:2]) + 0.5
    rings, white = [], []
    for c, r in ((lm[468], lm[469:473]), (lm[473], lm[474:478])):
        size = np.linalg.norm(r - c, axis=1).mean()
        d, low = np.hypot(x - c[0], y - c[1]) / size, (y - c[1]) / size
        rings.append([np.median(im[(d > a) & (d < b) & (low > -0.1) & (low < 0.7)], 0) for a, b in ((0.45, 0.62), (0.62, 0.78), (0.78, 0.95))])
        w = im[(d > 1.15) & (d < 1.6) & (np.abs(low) < 0.3)]
        white.append(np.median(w[w.mean(1) > np.quantile(w.mean(1), 0.6)], 0))
    target = np.mean(rings, 0) * 0.6 / np.mean(white)
    out = colour.astype(float)
    rows = np.linspace(0, 1, colour.shape[1])
    now = linear(out[..., :3] / 255)
    have = np.stack([np.median(now[:, (rows > a) & (rows < b)], (0, 1, 2)) for a, b in ((0.35, 0.5), (0.5, 0.75), (0.75, 0.92))])
    gain = target / np.maximum(have, 1e-4)
    print("iris: rings %s against the maps %s" % (target.round(3).tolist(), have.round(3).tolist()))
    g = np.stack([np.interp(rows, (0.42, 0.62, 0.85), gain[:, k]) for k in range(3)], -1)
    out[..., :3] = 255 * srgb(now * g[None, :, None])
    return np.round(out).clip(0, 255).astype(colour.dtype)


def main(model, landmarks, uv_file, refined, folder, config, checkout, source, skin_file, settings_file, out, out_settings, picture=None):
    t, r, s = Target(model, uv_file), np.load(refined), yrnb.read(source)
    place, normal, on, xt, tris = square(t, r["x"].astype(float))
    lm = np.load(landmarks)
    number = np.full(len(t.head.v), 0)
    number[t.head.skin_ids] = np.arange(len(t.head.skin_ids))
    uv0 = np.zeros((len(t.head.skin_ids), 2))
    uv0[t.weld0] = t.uv0 / 65535
    marks = (uv0[number[lm["ids"]]] * lm["bary"][..., None]).sum(1) * N
    im = Image.new("L", (N * 4, N * 4))
    ImageDraw.Draw(im).polygon([tuple(p * 4) for p in marks[LIP_OUT]], fill=255)
    soft_lip = blur(np.asarray(im.resize((N, N), Image.BOX)) / 255.0, 0.6)
    lip = soft_lip > 0.5
    data = json.load(open(config, encoding="utf-8"))["views"]
    colour, weight, kinds = [], [], []
    for q, cam in zip(data, r["cams"]):
        view = np.load(f"{folder}/{q['name']}.npz")
        c, w, k, whole = sample(q["image"], view, cam, place, normal, on, xt, tris)
        print(q["name"], "%.0f %% of the square seen" % (100 * (w > 0.3).mean()))
        colour.append(delight(c, w, normal, ndimage.binary_dilation(lip, iterations=3)))
        weight.append(w)
        kinds.append(k)
        if q is data[0]:
            front, front_marks = whole, view["landmarks"][:, :2]
    for i in range(1, len(colour)):  # the profiles to the exposure of the front picture
        both = np.sqrt(weight[0] * weight[i]) * ~lip
        shift = np.array([np.median((colour[0] - colour[i])[..., k][both > 0.1]) for k in range(3)])
        print(data[i]["name"], "against the front", shift.round(3), "over", int((both > 0.1).sum()), "texels")
        colour[i] += shift
    W = np.stack(weight) * np.array([1.6] + [1.0] * (len(colour) - 1))[:, None, None]
    low, fine = 0, 0
    pick = np.argmax(np.stack([blur(w, 4) for w in W]), 0)
    own = np.stack([blur((pick == i).astype(float), 2) * (w > 0.02) for i, w in enumerate(W)])
    own /= np.maximum(own.sum(0), 1e-6)
    for c, w, o in zip(colour, W, own):
        soft, k = blurred(c, (w > 0.02).astype(float), 3.0)
        low = low + soft * (w * (k > 0.02))[..., None]
        fine = fine + (c - soft) * (o * smooth(0.3, 0.9, k))[..., None]
    low = low / np.maximum(W.sum(0), 1e-6)[..., None]
    seen = np.clip(W.max(0) * 1.5, 0, 1)

    skin = Skin(checkout)
    face = (seen > 0.8) & ~ndimage.binary_dilation(lip, iterations=6)
    level = low.mean(-1)
    a, b = np.quantile(level[face], [0.25, 0.75])
    mid = np.median(low[face & (level > a) & (level < b)], 0)
    target = np.exp(mid - mid.mean())
    for _ in range(40):
        target *= np.exp((LIGHTNESS - lab(target)[0]) * 0.03)
    light, p0 = skin.invert(np.log(target), [np.log(0.008), np.log(0.012)], 0.25, 1.0)
    move = np.log(target) - mid - light
    print("skin L* a* b* %s -> melanin %.4f, blood %.4f" % (lab(target).round(1), *np.exp(p0)))
    light, p = skin.invert(low + move, p0, 0.14, np.array(0.40), noise=0.02)
    _, pl = skin.invert(low + move, p0 + [0.0, 1.0], 0.15, np.array([0.3, 0.9]), noise=0.02)  # lips are red, not brown
    p = p * (1 - soft_lip[..., None]) + pl * soft_lip[..., None]
    trust = seen * np.exp(-(np.maximum(light - 0.03, 0) / 0.12) ** 2) * np.exp(-(np.minimum(light + 0.08, 0) / 0.25) ** 2)
    trust = np.where(lip, seen, trust)
    smooth_p = fill(p, trust * ~lip, [1.5, 3, 6, 12, 24, 48]) * (1 - soft_lip[..., None]) + fill(p, trust * lip, [1.5, 3, 6, 12]) * soft_lip[..., None]
    # Fine part: what changes all channels alike is relief or gloss, the rest pigment.
    J = np.concatenate([np.ones((3, 1)), skin.log(p0)[1]], 1)
    K = np.linalg.solve(J.T @ J / 0.012 ** 2 + np.diag([1 / 0.06 ** 2, 1 / 0.14 ** 2, 1 / 0.10 ** 2]), J.T / 0.012 ** 2)
    part = (fine @ K.T)[..., 1:] * np.clip(W.max(0) * 1.5, 0, 1)[..., None]
    yy, xx = np.indices((N, N))
    nose = np.min([np.hypot(xx - q[0], yy - q[1]) for q in marks[NOSE]], 0) < 11 * N / 400  # nostrils are dark as well
    dark = -fine.mean(-1) * ~nose * ndimage.binary_erosion(ndimage.binary_closing(W[0] > 0.3, iterations=2), iterations=10) * ~ndimage.binary_dilation(lip, iterations=4)
    spot = np.clip((dark - 0.22) / 0.2, 0, 1)  # an isolated dark point is pigment whatever the split says
    lab_, count = ndimage.label(spot > 0)
    size = ndimage.sum(spot > 0, lab_, np.arange(count + 1))
    alone = (size[lab_] >= 2) & (size[lab_] <= 14) & (lab_ > 0)
    part[..., 0] = np.clip(part[..., 0], -0.25, 0.25) + np.where(alone, 4.5 * dark, 0)
    part[..., 1] = np.clip(part[..., 1], -0.25, 0.25)
    print("marks kept as pigment: %d" % len(np.unique(lab_[alone])))
    whole = np.clip(smooth_p + part, np.log(0.0015), np.log(0.12))

    tables = dict(np.load(skin_file))
    G, C = tables["learned_grids"].view(np.float16).astype(float), tables["skin_colour_fields"].view(np.float16).astype(float)
    lining = C[1, ..., 1] > 0.03
    G[0, ..., 0], G[0, ..., 1] = p0  # the mean; the fields hold the rest at their full size
    G[3, ..., 3] = 0  # colour strokes of somebody else
    C[4, ..., :2] = np.where(lining[..., None], C[4, ..., :2], whole - p0)
    C[1, ..., :2] = np.where(lining[..., None], C[1, ..., :2], np.exp(whole))
    tables["learned_grids"], tables["skin_colour_fields"] = half(G), half(C)
    grid = s["spot_grid"].copy()
    grid.reshape(-1, 2)[:, 1] = 0
    tables["spot_grid"] = grid
    shadow = s["hair_shadow"].copy()
    fine_marks = marks * 2
    yy, xx = np.indices((1024, 1024))
    far = np.min([np.hypot(xx - q[0], yy - q[1]) for q in fine_marks[cameras.BROW]], 0) * 400 / 1024
    keep = np.clip((15 - far) / 4, 0, 1)[..., None]  # eyebrows: their own shade stays
    shadow[0] = np.round(shadow[0] * keep + np.array([0, 128, 128, 128]) * (1 - keep))
    shadow[1] = np.round(shadow[1] * keep + np.array([255, 255, 255, 0]) * (1 - keep))
    tables["hair_shadow"] = shadow
    tables["iris_colour"] = iris_gain(front, front_marks, tables["iris_colour"])
    mean = np.exp(np.median(whole[lip & (seen > 0.5)], 0))
    print("lips: melanin %.4f, blood %.4f" % tuple(mean))
    np.savez(out, **tables)
    both = np.where(kinds[0] > 0, kinds[0], np.maximum.reduce(kinds[1:]))
    settings = dict(np.load(settings_file))
    w = settings["person_settings"].copy()
    f = w.view(np.float32).reshape(-1)
    f[8:10] = mean  # struct PersonSettings: lips, shirt, neckline
    f[23] = 1 + CLOTH_TONE
    f[24:56] = neckline(kinds, f[24:56].copy())
    settings["person_settings"] = w
    np.savez(out_settings, **settings)
    if picture:
        show = lambda a: np.round(255 * np.clip(a, 0, 1)).astype(np.uint8)[::-1]  # noqa: E731
        kind = np.array([[40, 40, 40], [200, 80, 40], [240, 190, 160], [60, 110, 230]], float) / 255
        rows = [srgb(np.exp(low + move)) * (seen > 0.05)[..., None], srgb(np.exp(skin.log(whole)[0])), np.repeat((0.5 + 1.5 * light)[..., None], 3, 2), kind[both.astype(int)]]
        Image.fromarray(np.concatenate([show(a) for a in rows], 1)).save(picture)


if __name__ == "__main__":
    main(*sys.argv[1:])
