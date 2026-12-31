"""One portrait as the inverse renderer sees it: normals and their trust, outline with the thickness of the hair, landmarks, nostrils."""
from __future__ import annotations

import os
import sys

import numpy as np
import torch
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cameras  # noqa: E402

F = torch.float32
LIDS = [33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7, 263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373,
        390, 249]
NOSTRILS = [98, 97, 2, 326, 327, 64, 294, 48, 278, 1, 4, 5, 195, 197, 129, 358, 60, 290, 99, 328, 240, 460, 75, 305]
LIPS = [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 185, 40, 39, 37, 0, 267, 269, 270, 409, 78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 191,
        80, 81, 82, 13, 312, 311, 310, 415]


def nostril_holes(path, points, size):
    """Signed distance (px, inside negative) to the dark openings of a front portrait and the points of their edges. `points`:
    landmarks in pixels of a picture `size` high."""
    from PIL import Image
    im = Image.open(path).convert("L")
    a = np.asarray(im.resize((round(im.size[0] * size / im.size[1]), size), Image.LANCZOS)).astype(float) / 255
    mm = np.linalg.norm(points[64] - points[294]) / 34  # wide enough for a threshold in millimetres
    y, x = np.mgrid[0:a.shape[0], 0:a.shape[1]]
    middle = (points[98] + points[327]) / 2
    box = (np.abs(x - middle[0]) < 13 * mm) & (np.abs(y - middle[1] + 3 * mm) < 7 * mm)
    soft = ndimage.gaussian_filter(a, 0.25 * mm)
    label, n = ndimage.label(box & (soft < 0.5 * np.median(soft[box])))
    area = ndimage.sum_labels(np.ones_like(a), label, np.arange(1, n + 1)) if n else np.zeros(0)
    hole = np.isin(label, 1 + np.argsort(-area)[:2]) if n else np.zeros_like(box)
    print("nostrils of the front portrait, mm2:", np.round(np.sort(-area)[:2] / -mm ** 2, 1).tolist())
    r, c = np.nonzero(hole & ~ndimage.binary_erosion(hole))
    return ndimage.distance_transform_edt(~hole) - ndimage.distance_transform_edt(hole), np.stack([c, r], 1) + 0.5, len(area) >= 2


class View:
    def __init__(self, folder, name, size, o, mm_per_px):
        d = np.load(f"{folder}/{name}.npz")
        self.name = name
        h, w = d["matte"].shape
        self.k = size / h
        grid = ((np.arange(size) + 0.5) / self.k - 0.5)
        pick = np.clip(np.round(grid).astype(int), 0, h - 1)
        at = np.ix_(pick, np.clip(np.round((np.arange(round(w * self.k)) + 0.5) / self.k - 0.5).astype(int), 0, w - 1))
        self.h, self.w = size, len(at[1][0])
        smoothing = max(0.0, 0.5 / self.k - 0.5)
        n = np.stack([ndimage.gaussian_filter(d["normal"][..., k].astype("f4"), smoothing)[at] if smoothing > 0.05 else d["normal"][..., k].astype("f4")[at] for k in range(3)], -1)
        n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6)
        kind, matte, doubt = d["kind"][at], d["matte"][at].astype("f4"), d["doubt"][at].astype("f4")
        solid = ndimage.binary_opening(matte > 0.5, iterations=2)
        px = 1 / mm_per_px
        skin = (kind == 2) & solid
        core = ndimage.binary_erosion(skin, iterations=max(1, round(0.7 * px)))
        hair = (kind == 1) & solid
        hair = ndimage.binary_opening(hair, iterations=max(1, round(2 * px)))
        core &= ndimage.distance_transform_edt(~hair) > 4 * px
        # Hair and eyebrows bend the normals of the skin next to them.
        weight = core / (1 + (doubt / 12) ** 2)
        points = d["landmarks"][:, :2] * self.k
        self.eyes = np.zeros((self.h, self.w), bool)
        from PIL import Image, ImageDraw
        im = Image.new("L", (self.w, self.h))
        for ring in (LIDS[:16], LIDS[16:]):
            ImageDraw.Draw(im).polygon([tuple(p) for p in points[ring]], fill=255)
        self.eyes = ndimage.binary_dilation(np.asarray(im) > 0, iterations=max(1, round(0.3 * px)))
        weight = weight * ~self.eyes
        # On cheeks, forehead and chin the normal network turns gloss into folds. Only their wide form counts; eyes, nose, mouth and ears
        # (outside the oval of the face) keep every detail.
        full, sharp = n, np.zeros((self.h, self.w))
        y, x = np.mgrid[0:self.h, 0:self.w]
        for ids, reach in ((LIDS, 7.0), (NOSTRILS[:2] + NOSTRILS[3:12] + [1, 2, 4], 6.0), (LIPS, 3.5)):
            far = np.min([(x + 0.5 - u) ** 2 + (y + 0.5 - w_) ** 2 for u, w_ in points[ids]], 0)
            sharp = np.maximum(sharp, np.exp(-0.5 * far / (reach * px) ** 2))
        im = Image.new("L", (self.w, self.h))
        ImageDraw.Draw(im).polygon([tuple(p) for p in points[cameras.OVAL]], fill=255)
        sharp = np.maximum(sharp, ndimage.gaussian_filter((np.asarray(im) == 0).astype("f4"), 3 * px))[..., None]
        soft = np.stack([ndimage.gaussian_filter(n[..., k] * skin, o["plain_mm"] * px) for k in range(3)], -1)
        soft /= np.maximum(np.linalg.norm(soft, axis=-1, keepdims=True), 1e-6)
        n = np.where(skin[..., None], sharp * n + (1 - sharp) * soft, n)
        n /= np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-6)
        # Cropped hair follows the skull: its wide form counts a little.
        wide_n = np.stack([ndimage.gaussian_filter(n[..., k], 6 * px) for k in range(3)], -1)
        wide_n /= np.maximum(np.linalg.norm(wide_n, axis=-1, keepdims=True), 1e-6)
        inner = ndimage.binary_erosion(hair, iterations=max(1, round(5 * px)))
        n, full = (np.where(inner[..., None], wide_n, q) for q in (n, full))
        self.skin_weight = torch.tensor(weight, dtype=F).cuda()
        weight = np.where(inner, o["hair_normal"], weight)
        self.normal = torch.tensor(full, dtype=F).cuda()  # for the report
        self.wide = torch.tensor(n, dtype=F).cuda()  # what the surface is asked for
        self.weight = torch.tensor(weight, dtype=F).cuda()
        self.inside = torch.tensor(solid).cuda()
        self.kind = torch.tensor(kind.astype("i8")).cuda()
        sdf = ndimage.distance_transform_edt(~solid) - ndimage.distance_transform_edt(solid)
        rim_r, rim_c = np.nonzero(solid & ~ndimage.binary_erosion(solid, iterations=1, border_value=1))
        # Which part the outline shows: skin exactly, hair with its thickness, clothes not at all. Lashes are thin: they fail the opening.
        wide = np.stack([ndimage.uniform_filter((kind == k).astype("f4"), 9) for k in (1, 2, 3)], -1)
        part = 1 + wide[rim_r, rim_c].argmax(-1)
        top, bottom = points[10, 1], points[152, 1]
        up = np.clip((points[10, 1] + 0.25 * (bottom - top) - rim_r) / (0.35 * (bottom - top)), 0, 1)
        thick = np.where(part == 1, (o["hair_mm"]["side"] + (o["hair_mm"]["top"] - o["hair_mm"]["side"]) * up) * px, 0)
        use = np.where(part == 2, 1.0, np.where(part == 1, 0.35, 0.0))
        # Close to clothes the cut of the shirt is no outline of the body.
        cloth = ndimage.distance_transform_edt(kind != 3)
        use = use * (cloth[rim_r, rim_c] > 5 * px) * (rim_r < self.h - 4) * (rim_c > 3) * (rim_c < self.w - 4)
        near = ndimage.distance_transform_edt(np.isin(np.arange(self.h * self.w).reshape(self.h, self.w), rim_r * self.w + rim_c, invert=True), return_indices=True)[1]
        table_t, table_u = np.zeros((self.h, self.w), "f4"), np.zeros((self.h, self.w), "f4")
        table_t[rim_r, rim_c], table_u[rim_r, rim_c] = thick, use
        self.offset = torch.tensor(table_t[near[0], near[1]], dtype=F).cuda()
        self.use = torch.tensor(table_u[near[0], near[1]], dtype=F).cuda()
        self.sdf = torch.tensor(sdf, dtype=F).cuda()
        skin_rim = use >= 1
        self.rim = torch.tensor(np.stack([rim_c[skin_rim], rim_r[skin_rim]], 1) + 0.5, dtype=F).cuda()
        self.points = torch.tensor(points[:468], dtype=F).cuda()
        y, x = np.mgrid[0:self.h, 0:self.w]
        x, y = (x / self.w * 2 - 1).astype("f4"), (y / self.h * 2 - 1).astype("f4")
        self.waves = torch.tensor(np.stack([np.ones_like(x), x, y, x * y, x * x, y * y], -1), dtype=F).cuda()
        self.region = torch.tensor(((kind == 2) & solid)).cuda()

    def sample(self, table, xy):
        g = torch.stack([xy[:, 0] / self.w * 2 - 1, xy[:, 1] / self.h * 2 - 1], 1)[None, None]
        return torch.nn.functional.grid_sample(table[None, None], g, align_corners=False, padding_mode="border")[0, 0, 0]
