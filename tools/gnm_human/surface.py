"""Bakes a CC0 MakeHuman skin (HM08 UV) onto the GNM Head UV as the albedo of a virtual person.

usage: python -P surface.py <gnm_head.npz> <mp_gnm.json> <hm08 base.obj> <skin diffuse .png> <gnm_pool.yhpool> <out .npy>

Only the head island of the HM08 layout is read. The two heads are registered by landmarks (MediaPipe indices on GNM, the
picks of data/hm08_landmarks.json on HM08) with a thin-plate spline; every GNM texel takes the colour of the nearest
point of the warped HM08 head. The result is a uint8 (SIZE, SIZE, 4) sRGB map, alpha = weight of the map.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage
from scipy.interpolate import RBFInterpolator
from scipy.spatial import cKDTree

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gnm  # noqa: E402
import yrnb  # noqa: E402

SIZE = 1024
EYE_HALF_HEIGHT = 0.085  # dm


def hm08_head(path):
    """Skin triangles of the HM08 head island: vertices, uvs (v down), vertex and uv indices."""
    v, vt, faces, group = [], [], [], None
    for line in Path(path).read_text().splitlines():
        p = line.split()
        if not p:
            continue
        if p[0] == "v":
            v.append(p[1:4])
        elif p[0] == "vt":
            vt.append(p[1:3])
        elif p[0] == "g":
            group = p[1]
        elif p[0] == "f" and group == "body":
            c = [tuple(int(i) - 1 for i in s.split("/")[:2]) for s in p[1:]]
            faces += [(c[0], c[k], c[k + 1]) for k in range(1, len(c) - 1)]
    v, vt, f = np.array(v, float), np.array(vt, float), np.array(faces)
    vt[:, 1] = 1 - vt[:, 1]
    fv, ft = f[..., 0], f[..., 1]
    mid, centre = vt[ft].mean(1), v[fv].mean(1)
    keep = (centre[:, 1] > 5.6) & (mid[:, 0] > 0.6)  # no other body region is ever read
    keep &= ~((mid[:, 0] > 0.75) & (mid[:, 1] > 0.858))  # the island of the mouth cavity
    return v, vt, fv[keep], ft[keep]


def outside_eyes(points):
    """False where the diffuse maps paint iris, lash line and socket: GNM's fuller lids would pick those up."""
    marks = json.loads((HERE / "data/hm08_landmarks.json").read_text())["mediapipe"]
    keep = np.ones(len(points), bool)
    for outer, inner, up, down in (("33", "133", "159", "145"), ("263", "362", "386", "374")):
        a, b, c, d = (np.array(marks[i]) for i in (outer, inner, up, down))
        mx, my = (a[0] + b[0]) / 2, (c[1] + d[1]) / 2
        keep &= ((points[:, 0] - mx) / (0.76 * abs(a[0] - b[0]))) ** 2 + ((points[:, 1] - my) / EYE_HALF_HEIGHT) ** 2 >= 1
    return keep


def raster(xy, tris, size):
    """Triangle id and barycentrics of every pixel of a (size, size) picture."""
    ids = np.full((size, size), -1)
    bary = np.zeros((size, size, 3))
    for i, t in enumerate(tris):
        p = xy[t]
        lo = np.maximum(np.floor(p.min(0) - 0.5).astype(int), 0)
        hi = np.minimum(np.ceil(p.max(0) + 0.5).astype(int), size - 1)
        d = (p[1, 0] - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * (p[1, 1] - p[0, 1])
        if (hi < lo).any() or abs(d) < 1e-12:
            continue
        x, y = np.meshgrid(np.arange(lo[0], hi[0] + 1), np.arange(lo[1], hi[1] + 1))
        qx, qy = x + 0.5 - p[0, 0], y + 0.5 - p[0, 1]
        b1 = (qx * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * qy) / d
        b2 = ((p[1, 0] - p[0, 0]) * qy - qx * (p[1, 1] - p[0, 1])) / d
        b = np.stack([1 - b1 - b2, b1, b2], -1)
        inside = (b >= -1e-6).all(-1)
        ids[y[inside], x[inside]] = i
        bary[y[inside], x[inside]] = b[inside]
    return ids, bary


def bilinear(img, uv):
    h, w = img.shape[:2]
    x = np.clip(uv[:, 0] * w - 0.5, 0, w - 1.001)
    y = np.clip(uv[:, 1] * h - 0.5, 0, h - 1.001)
    x0, y0 = x.astype(int), y.astype(int)
    fx, fy = (x - x0)[:, None], (y - y0)[:, None]
    return ((img[y0, x0] * (1 - fx) + img[y0, x0 + 1] * fx) * (1 - fy)
            + (img[y0 + 1, x0] * (1 - fx) + img[y0 + 1, x0 + 1] * fx) * fy)


def landmarks(head, mp_path):
    """Pairs (point on the mean GNM head, point on HM08)."""
    mp = json.loads(Path(mp_path).read_text())
    marks = (head.v[np.array(mp["ids"])] * np.array(mp["bary"])[..., None]).sum(1)
    picks = json.loads((HERE / "data/hm08_landmarks.json").read_text())
    # The mean head is symmetric, two of the indices are not: take the mirror of their partners.
    for bad, good in ((61, 291), (234, 454)):
        marks[bad] = marks[good] * [-1, 1, 1]
    src = [marks[int(i)] for i in picks["mediapipe"]]
    dst = list(picks["mediapipe"].values())
    ears = head.v[head.groups["ears"]]
    for side, sign in (("right", -1), ("left", 1)):
        e = ears[ears[:, 0] * sign > 0]
        for name, point in (("top", e[e[:, 1].argmax()]), ("bottom", e[e[:, 1].argmin()])):
            src.append(point)
            x, y, z = picks["ears"][name]
            dst.append([sign * x, y, z])
    top = head.v[head.skin_ids]
    top = top[top[:, 1] > marks[168, 1]]  # above the eyes: the lowest rim of the neck reaches further back than the skull
    for name, point in (("crown", top[top[:, 1].argmax()]), ("occiput", top[top[:, 2].argmin()])):
        src.append(point)
        dst.append(picks["skull"][name])
    return np.array(src), np.array(dst, float)


def main(model, mp_path, obj, diffuse, pool_path, out):
    head = gnm.Head(model)
    pool = yrnb.read(Path(pool_path))
    uq, q = pool["cage_uv_quads"].astype(int), pool["cage_quads"].astype(int)
    uv = pool["cage_uvs"].astype(float) / 65535
    point = np.zeros((len(uv), 3))
    point[uq.reshape(-1)] = head.v[head.skin_ids][q.reshape(-1)]
    tris = np.r_[uq[:, [0, 1, 2]], uq[:, [0, 2, 3]]]
    ids, bary = raster(uv * SIZE, tris, SIZE)
    covered = ids >= 0
    p = (point[tris[ids[covered]]] * bary[covered][..., None]).sum(1)

    src, dst = landmarks(head, mp_path)
    # A similarity first, so that the spline only has to carry what is left of the difference of shape.
    ca, cb = src.mean(0), dst.mean(0)
    u, s, vt_ = np.linalg.svd((dst - cb).T @ (src - ca))
    flip = np.diag([1, 1, np.sign(np.linalg.det(u @ vt_))])
    r = u @ flip @ vt_
    k = (s * np.diag(flip)).sum() / ((src - ca) ** 2).sum()
    place = lambda x: k * (x - ca) @ r.T + cb  # noqa: E731
    spline = RBFInterpolator(place(src), dst - place(src), kernel="thin_plate_spline", smoothing=1e-3)
    moved = place(p)
    moved = moved + np.concatenate([spline(moved[i:i + 20000]) for i in range(0, len(moved), 20000)])

    v, vt, fv, ft = hm08_head(obj)
    rng = np.random.default_rng(0)
    area = np.linalg.norm(np.cross(v[fv[:, 1]] - v[fv[:, 0]], v[fv[:, 2]] - v[fv[:, 0]]), axis=1)
    pick = rng.choice(len(fv), 600000, p=area / area.sum())
    a, b = rng.random((2, len(pick)))
    flip2 = a + b > 1
    a[flip2], b[flip2] = 1 - a[flip2], 1 - b[flip2]
    w = np.stack([1 - a - b, a, b], 1)[..., None]
    surface, coords = (v[fv[pick]] * w).sum(1), (vt[ft[pick]] * w).sum(1)
    skin = outside_eyes(surface)
    surface, coords = surface[skin], coords[skin]
    _, near = cKDTree(surface).query(moved)
    img = np.asarray(Image.open(diffuse).convert("RGB"), float)
    colour = bilinear(img, coords[near])

    # Below the jaw the two necks differ too much to map: fade into the mean colour of the cheeks.
    low = place(p)[:, 1]
    chin = dst[list(json.loads((HERE / "data/hm08_landmarks.json").read_text())["mediapipe"]).index("152")][1]
    fade = np.clip((low - (chin - 0.35)) / 0.3, 0, 1)[:, None]
    cheek = colour[np.linalg.norm(moved - dst[list(json.loads((HERE / "data/hm08_landmarks.json").read_text())["mediapipe"]).index("1")], axis=1) < 0.45]
    colour = fade * colour + (1 - fade) * np.median(cheek, 0)

    out_map = np.zeros((SIZE, SIZE, 3))
    out_map[covered] = colour
    # Dilate into the gutters, so that filtering at the seams of the UV layout stays on skin.
    _, nearest = ndimage.distance_transform_edt(~covered, return_indices=True)
    out_map = out_map[nearest[0], nearest[1]]
    # The map only counts on the outer skin: sockets, mouth sock and nostril pockets keep the colour of the renderer.
    weight = np.zeros(len(uv))
    weight[uq.reshape(-1)] = head.skin_group("skin_exterior")[q.reshape(-1)]
    alpha = np.zeros((SIZE, SIZE))
    alpha[covered] = (weight[tris[ids[covered]]] * bary[covered]).sum(1)
    alpha = ndimage.gaussian_filter(alpha[nearest[0], nearest[1]], 2.0)
    rgba = np.zeros((SIZE, SIZE, 4), np.uint8)
    rgba[..., :3] = np.clip(out_map + 0.5, 0, 255)
    rgba[..., 3] = np.clip(255 * alpha + 0.5, 0, 255)
    np.save(out, rgba)
    Image.fromarray(rgba[..., :3]).save(Path(out).with_suffix(".png"))


if __name__ == "__main__":
    main(*sys.argv[1:7])
