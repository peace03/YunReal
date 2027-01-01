"""Everything the reconstruction reads from the portraits: 478 landmarks, surface normals and a head mask per view.

usage: python -I view_inputs.py map <gnm_head.npz> <face_landmarker.task> <out mp_gnm.npz>
       python -I view_inputs.py nobody <human_pool.yhpool> <person.yhuman> <face_landmarker.task> <out .npz>
       python -I view_inputs.py views <views.json> <model folder> <out folder>
       python -I view_inputs.py skin <views.json> <model folder> <out folder>
`map` finds the GNM surface point behind every landmark from renders of the mean head. `views` writes <name>.npz per
portrait. Model folder: mediapipe/face_landmarker.task and selfie_multiclass.tflite (Apache-2.0), david/normal.onnx and david/matte.onnx (MIT).
`skin` writes just the masks and landmarks of the existing MediaPipe models, without DAViD.
Portraits and all outputs are local data and are never committed.
"""
from __future__ import annotations

import json
import os
import sys
import time

import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


def detector(path):
    from mediapipe.tasks import python as tasks
    from mediapipe.tasks.python import vision
    options = vision.FaceLandmarkerOptions(base_options=tasks.BaseOptions(model_asset_buffer=open(path, "rb").read()), num_faces=1,
                                           min_face_detection_confidence=0.2)
    return vision.FaceLandmarker.create_from_options(options)


def landmarks(find, picture, pads=(0.0, 0.15, 0.3), sizes=(512, 768, 1024)):
    """Median over paddings and sizes, px of the given picture, and the spread of the runs in px."""
    import mediapipe as mp
    h, w = picture.shape[:2]
    runs = []
    for size in sizes:
        k = size / max(h, w)
        small = np.asarray(Image.fromarray(picture).resize((round(w * k), round(h * k)), Image.LANCZOS))
        for pad in pads:
            p = int(pad * size)
            q = np.ascontiguousarray(np.pad(small, ((p, p), (p, p), (0, 0)), mode="edge"))
            r = find.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=q))
            if r.face_landmarks:
                runs.append(np.array([[a.x * q.shape[1] - p, a.y * q.shape[0] - p] for a in r.face_landmarks[0]]) / k)
    if not runs:
        return None, None
    runs = np.array(runs)
    mid = np.median(runs, 0)
    return mid, np.median(np.linalg.norm(runs - mid, axis=2), 0)


def unit(n):
    return n / np.maximum(np.linalg.norm(n, axis=-1, keepdims=True), 1e-9)


class Net:
    def __init__(self, path):
        import onnxruntime as ort
        options = ort.SessionOptions()
        options.intra_op_num_threads = max(1, (os.cpu_count() or 8) // 2)
        self.session = ort.InferenceSession(path, options, providers=["CPUExecutionProvider"])
        self.name = self.session.get_inputs()[0].name

    def __call__(self, square):
        x = np.asarray(Image.fromarray(square).resize((512, 512), Image.LANCZOS)).astype("f4")[..., ::-1] / 255
        out = self.session.run(None, {self.name: x.transpose(2, 0, 1)[None].copy()})[0]
        return np.squeeze(out)


def crop(picture, box):
    """Square crop [cx, cy, size], repeated at the picture edge, and the place of its pixels."""
    h, w = picture.shape[:2]
    cx, cy, s = (int(round(v)) for v in box)
    x, y = np.arange(cx - s // 2, cx - s // 2 + s), np.arange(cy - s // 2, cy - s // 2 + s)
    return picture[np.clip(y, 0, h - 1)][:, np.clip(x, 0, w - 1)], x, y


def grown(a, s):
    a = a if a.ndim == 3 else a[..., None]
    return np.stack([np.asarray(Image.fromarray(a[..., k].astype("f4")).resize((s, s), Image.BICUBIC)) for k in range(a.shape[2])], -1)


def normals(net, picture, boxes):
    """Camera axes (x right, y up, z to the viewer). The first box sets the wide form; later, closer ones add only what
    is finer than a fourteenth of their size, because a close crop has a cast of its own. Also returns how much the
    mirrored copy of the picture disagrees (degrees)."""
    h, w = picture.shape[:2]
    out, doubt = np.zeros((h, w, 3)), np.zeros((h, w))
    for i, box in enumerate(boxes):
        q, x, y = crop(picture, box)
        s = len(x)
        a = net(q).transpose(1, 2, 0)
        b = net(np.ascontiguousarray(q[:, ::-1])).transpose(1, 2, 0)[:, ::-1] * [-1, 1, 1]
        n = grown(unit(unit(a) + unit(b)), s)
        d = grown(np.degrees(np.arccos(np.clip((unit(a) * unit(b)).sum(-1), -1, 1))), s)[..., 0]
        ok = np.ix_((y >= 0) & (y < h), (x >= 0) & (x < w))
        at = np.ix_(y[(y >= 0) & (y < h)], x[(x >= 0) & (x < w)])
        if i == 0:
            out[at], doubt[at] = unit(n)[ok], d[ok]
            continue
        t = np.linspace(-1, 1, s)
        edge = np.clip((1 - np.abs(t)) / 0.3, 0, 1)
        g = (edge[:, None] * edge[None])[..., None]
        sigma = (s / 14, s / 14, 0)
        full = np.zeros((s, s, 3))
        full[ok] = out[at]
        low = ndimage.gaussian_filter(full, sigma, mode="nearest")
        mixed = unit(full * (1 - g) + g * unit(low + unit(n) - ndimage.gaussian_filter(unit(n), sigma, mode="nearest")))
        out[at] = mixed[ok]
        doubt[at] = (doubt[at] * (1 - g[..., 0][ok]) + g[..., 0][ok] * d[ok])
    return out, doubt


def matte(net, picture):
    h, w = picture.shape[:2]
    q, x, y = crop(picture, (w / 2, h / 2, max(h, w)))
    a = net(q)
    a = grown(a if a.ndim == 2 else a[0], len(x))[..., 0]
    return np.clip(a[np.ix_((y >= 0) & (y < h), (x >= 0) & (x < w))], 0, 1)


def classes(path, picture, m):
    """0 backdrop, 1 hair, 2 skin, 3 clothes per pixel. The network is 256 px wide, so its borders are moved to where the
    colour changes: hair is dark, skin is not, and clothes are either dark as well or paler than skin."""
    import mediapipe as mp
    from mediapipe.tasks import python as tasks
    from mediapipe.tasks.python import vision
    options = vision.ImageSegmenterOptions(base_options=tasks.BaseOptions(model_asset_buffer=open(path, "rb").read()), output_confidence_masks=True)
    with vision.ImageSegmenter.create_from_options(options) as net:
        r = net.segment(mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(picture)))
        c = np.stack([np.squeeze(a.numpy_view()) for a in r.confidence_masks], -1)
    if m is None:
        m = 1 - c[..., 0]
    p = np.stack([c[..., 0], c[..., 1], c[..., 2] + c[..., 3] + c[..., 5], c[..., 4]], -1).astype("f4")
    wide = max(picture.shape[:2]) / 128
    p = np.stack([ndimage.gaussian_filter(p[..., k], wide) for k in range(4)], -1)
    luma = ndimage.gaussian_filter(picture.astype("f4") @ [0.299, 0.587, 0.114], 1.5)
    dark = np.clip((95 - luma) / 40, 0.02, 0.98)
    worn = luma[c[..., 4] > 0.8]
    cloth, bare = dark, 1 - dark
    if len(worn) and np.median(worn) > 140:  # light clothes: skin is redder
        red = ndimage.gaussian_filter(picture[..., 0].astype("f4") - picture[..., 2], 1.5)
        warm = np.clip((red - 22) / 20, 0.02, 0.98)
        cloth, bare = (1 - warm) * (1 - dark), (1 - dark) * np.where(p[..., 3] > 0.2, warm, 1)
    p *= np.stack([np.ones_like(luma), dark, bare, cloth], -1)
    out = np.where(m > 0.5, 1 + p[..., 1:].argmax(-1), 0)
    thin = (out == 2) & ~ndimage.binary_opening(out == 2, iterations=3)  # the pale rim of hair against the backdrop is no skin
    near = ndimage.distance_transform_edt(thin | (out == 0), return_distances=False, return_indices=True)
    out = np.where(thin, out[tuple(near)], out)
    return out.astype("u1")


def views(config, models, out):
    os.makedirs(out, exist_ok=True)
    data = json.load(open(config, encoding="utf-8"))
    find, normal_net, matte_net = detector(models + "/mediapipe/face_landmarker.task"), Net(models + "/david/normal.onnx"), Net(models + "/david/matte.onnx")
    for v in data["views"]:
        start = time.time()
        a = np.asarray(Image.open(v["image"]).convert("RGB"))
        points, spread = landmarks(find, a)
        lo, hi = points[:468].min(0), points[:468].max(0)
        size = (hi - lo).max()
        middle = (lo + hi) / 2
        k = max(a.shape[:2])
        boxes = [[a.shape[1] / 2, a.shape[0] / 2, k], [middle[0], middle[1], 1.45 * size]]
        width = np.linalg.norm(points[33] - points[133]) + np.linalg.norm(points[263] - points[362])
        for ids, grow in (([33, 133, 159, 145], 2.2), ([263, 362, 386, 374], 2.2), ([1, 2, 98, 327, 197], 2.4), ([61, 291, 0, 17], 1.9)):
            p = points[ids]
            e = max((p.max(0) - p.min(0)).max(), 0.35 * width)
            boxes.append([*(p.max(0) + p.min(0)) / 2, grow * e])
        n, doubt = normals(normal_net, a, boxes + v.get("boxes", []))
        m = matte(matte_net, a)
        kind = classes(models + "/mediapipe/selfie_multiclass.tflite", a, m)
        np.savez_compressed(f"{out}/{v['name']}.npz", kind=kind, landmarks=points, spread=spread, normal=n.astype("f2"), doubt=doubt.astype("f2"), matte=m.astype("f2"))
        print(v["name"], a.shape, "landmark spread px %.2f" % np.median(spread), "mirror doubt deg %.1f" % np.median(doubt[m > 0.5]), "%.1f s" % (time.time() - start), flush=True)


def skin(config, models, out):
    os.makedirs(out, exist_ok=True)
    with open(config, encoding="utf-8") as stream, detector(os.path.join(models, "mediapipe", "face_landmarker.task")) as find:
        for view in json.load(stream)["views"]:
            with Image.open(view["image"]) as image:
                rgb = np.asarray(image.convert("RGB"))
            points, spread = landmarks(find, rgb)
            if points is None:
                raise ValueError(f"{view['name']}: no face landmarks found")
            kind = classes(os.path.join(models, "mediapipe", "selfie_multiclass.tflite"), rgb, None)
            np.savez_compressed(os.path.join(out, view["name"] + ".npz"), kind=kind, landmarks=points, spread=spread)


def surface_map(x, shown, tone, skin, task, centre):
    """Triangle (row of `shown`) and barycentric place of every landmark on a mesh (metres, z to the front), seen in 15 renders.
    `skin` marks the rows that may hold one: what shows through the eyes and the mouth must not."""
    import torch
    import raster
    on = "cuda" if raster.GPU else "cpu"
    x, tone, centre = (torch.tensor(np.asarray(a), dtype=torch.float32, device=on) for a in (x, tone, centre))
    t, skin = torch.tensor(shown, device=on), torch.tensor(skin, device=on)
    n = raster.vertex_normals(x, t)
    find = detector(task)
    tri = np.full((15, 468), -1)
    bary = np.zeros((15, 468, 3))
    place = np.full((15, 468, 3), np.nan)
    size, f = 1024, 2900.0
    for k in range(15):
        yaw, pitch = np.radians([(-28, -14, 0, 14, 28)[k % 5], (-12, 0, 12)[k // 5]])
        a = np.array([[np.cos(yaw), 0, np.sin(yaw)], [0, 1, 0], [-np.sin(yaw), 0, np.cos(yaw)]])
        b = np.array([[1, 0, 0], [0, np.cos(pitch), -np.sin(pitch)], [0, np.sin(pitch), np.cos(pitch)]])
        r = torch.tensor(b @ a, dtype=torch.float32, device=on)
        p = (x - centre) @ r.T
        z = 1.1 - p[:, 2]
        xy = torch.stack([size / 2 + f * p[:, 0] / z, size / 2 - f * p[:, 1] / z], 1)
        hit = raster.rasterize(xy, z, t, size, size)
        w, v, c = raster.pixels(hit, xy, z, t)
        normal = torch.nn.functional.normalize(raster.interpolate(n @ r.T, v, c), dim=1)
        light = torch.nn.functional.normalize(torch.tensor([0.3, 0.5, 0.8], device=on), dim=0)
        picture = torch.full((size, size, 3), 0.35, device=on)
        picture[w[:, 0], w[:, 1]] = raster.interpolate(tone, v, c) * (0.35 + 0.75 * (normal @ light).clamp(0, 1))[:, None]
        rgb = (picture.clamp(0, 1).cpu().numpy() ** (1 / 1.6) * 255).astype("u1")
        points, _ = landmarks(find, rgb, pads=(0.0, 0.15), sizes=(768, 1024))
        if os.environ.get("MV_SHOW"):
            show = rgb.copy()
            if points is not None:
                for u in np.clip(points[:468].round().astype(int), 1, size - 2):
                    show[u[1] - 1:u[1] + 2, u[0] - 1:u[0] + 2] = (0, 255, 0)
            Image.fromarray(show).save(f"{os.environ['MV_SHOW']}_{k}.png")
        if points is None:
            print("no face in render", k)
            continue
        only = torch.where((hit >= 0) & skin[hit.clamp_min(0)], hit, -1)
        empty = ndimage.distance_transform_edt((only < 0).cpu().numpy(), return_indices=True)[1]
        for i in range(468):
            u = np.clip(np.floor(points[i]).astype(int), 0, size - 1)
            row, col = empty[:, u[1], u[0]]
            if np.hypot(row - u[1], col - u[0]) > 14:
                continue
            j = int(only[row, col])
            q = torch.tensor([col + 0.5, row + 0.5] if (row, col) != (u[1], u[0]) else points[i], dtype=torch.float32, device=on)
            c1 = raster.barycentric(q[None], xy[t[j]][None])[0] / z[t[j]]
            c1 = (c1 / c1.sum()).clamp(0, 1)
            c1 = c1 / c1.sum()  # a triangle smaller than a pixel does not hold the point
            tri[k, i], bary[k, i], place[k, i] = j, c1.cpu(), (x[t[j]] * c1[:, None]).sum(0).cpu()
    mid = np.nanmedian(place, 0)
    far = np.linalg.norm(place - mid, axis=2)
    best = np.nanargmin(np.where(np.isnan(far), 9, far), 0)
    spread = np.nanmedian(far, 0)
    every = np.arange(468)
    ok = np.isfinite(mid).all(1)
    print("landmarks found", ok.sum(), "scatter mm (25, 50, 75, 95 %)", np.quantile(spread[ok] * 1e3, [0.25, 0.5, 0.75, 0.95]).round(2))
    return tri[best, every], bary[best, every], spread, ok


def landmark_map(model, task, out):
    import gnm
    head = gnm.Head(model)
    keep = head.quads[(head.groups["skin"] | head.groups["eyes"])[head.quads].all(1)]
    t = gnm.triangles(keep)
    tone = np.full((len(head.v), 3), [0.80, 0.60, 0.50])
    for name, c in (("upper_lip", (0.62, 0.34, 0.32)), ("lower_lip", (0.62, 0.34, 0.32)), ("scleras", (0.9, 0.9, 0.9)), ("irises", (0.2, 0.12, 0.08)), ("pupils", (0.02,) * 3),
                    ("left_brow_region", (0.45, 0.33, 0.28)), ("right_brow_region", (0.45, 0.33, 0.28))):
        tone[head.groups[name]] = c
    t = t[~head.groups["eye_exteriors"][t].all(1)]  # the clear cornea shell
    skin = head.groups["skin_exterior"][t].all(1)
    tri, bary, spread, ok = surface_map(head.v, t, tone, skin, task, [0.0, 0.275, 0.05])
    np.savez(out, ids=t[tri], bary=bary, spread=spread, ok=ok)


def nobody_map(pool, person, task, out):
    """The same for the finished head of a Nobody person: `tri` numbers its drawn triangles."""
    from nobody_head import Nobody
    n = Nobody(pool, person)
    t = n.weld[n.triangles]
    balls = n.person["eye_ball_positions"].astype(float) * 1e3
    ball_t = n.pool["eye_ball_triangles"].astype(int)
    colour = np.full((len(n.x), 3), [0.80, 0.60, 0.50])
    uv = np.zeros((len(n.x), 2))
    uv[n.weld] = 400 * n.uv - [200, 0]
    lips = np.isin(n.part_of_triangle, ["agiz/M", "agiz/C", "agiz/i1"])
    colour[np.unique(t[lips])] = (0.62, 0.34, 0.32)
    brow = (abs(abs(uv[:, 0]) - 43) < 22) & (abs(uv[:, 1] - 296) < 5)
    colour[brow] = (0.45, 0.33, 0.28)
    middle = balls.reshape(2, -1, 3).mean(1)
    side = (np.arange(len(balls)) >= len(balls) // 2).astype(int)
    away = balls - middle[side]
    away /= np.maximum(np.linalg.norm(away, axis=1, keepdims=True), 1e-9)
    ball_colour = np.where(away[:, 2:] > 0.88, 0.1, 0.9) * np.ones(3)
    x = np.concatenate([n.x, balls]) / 1e3
    seen = np.isin(n.part_of_triangle, ["goz/I1", "goz/I2", "agiz/ic"], invert=True)
    tri, bary, spread, ok = surface_map(x, np.concatenate([t, ball_t + len(n.x)]), np.concatenate([colour, ball_colour]), np.r_[seen, np.zeros(len(ball_t), bool)], task, [0.0, -0.02, 0.05])
    np.savez(out, tri=tri, bary=bary, spread=spread, ok=ok)


if __name__ == "__main__":
    {"map": landmark_map, "nobody": nobody_map, "views": views, "skin": skin}[sys.argv[1]](*sys.argv[2:])
