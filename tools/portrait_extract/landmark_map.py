"""Finds the mesh point behind every MediaPipe face landmark: draws the neutral template with plain colours from many sides, runs the
detector on the pictures and looks up the triangle under each landmark. No photo, no portrait is involved.
usage: python landmark_map.py <shape folder> <face_landmarker.task> <out .npz> [contact sheet .png]"""
import sys
from pathlib import Path

import numpy as np

from head_mesh import Camera, Shape, raster, tri_normals, unit


def detector(path):
    from mediapipe.tasks import python as T
    from mediapipe.tasks.python import vision as V
    return V.FaceLandmarker.create_from_options(V.FaceLandmarkerOptions(
        base_options=T.BaseOptions(model_asset_buffer=Path(path).read_bytes()), num_faces=1, min_face_detection_confidence=0.2))


def detect(d, image, pads=(0, 100, 200)):
    """478 points in px (x, y, relative depth), median over several paddings; None without a face."""
    import mediapipe as mp
    out = []
    for p in pads:
        q = np.ascontiguousarray(np.pad(image, ((p, p), (p, p), (0, 0)), mode="edge"))
        r = d.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=q))
        if r.face_landmarks:
            h, w = q.shape[:2]
            out.append(np.array([[a.x * w - p, a.y * h - p, a.z * w] for a in r.face_landmarks[0]]))
    return np.median(out, 0) if out else None


def picture(shape, x, colour, cam, eyes):
    """Skin-coloured picture of a mesh with simple eyes, lips and brows, so that the detector sees a face."""
    uv, z = cam.project(x)
    hit, bary = raster(uv, z, shape.tris, cam.size)
    t = shape.tris[np.maximum(hit, 0)]
    n = unit((tri_normals(x, shape.tris)[t] * bary[..., None]).sum(2))
    view = unit(cam.eye - x.mean(0))
    side = unit(np.cross([0, 1, 0], view))
    light = 0.35 + 0.6 * np.maximum(0, n @ unit(0.4 * side + [0, 0.45, 0] + 0.8 * view)) + 0.15 * np.maximum(0, n @ unit(view - 0.8 * side))
    img = (colour[t] * bary[..., None]).sum(2) * light[..., None]
    img[hit < 0] = 0.25
    depth = np.where(hit >= 0, (z[t] * bary).sum(2), 1e9)
    X, Y = np.meshgrid(np.arange(cam.size[0]) + 0.5, np.arange(cam.size[1]) + 0.5)
    ray = np.stack([(X - cam.c[0]) / cam.f, (Y - cam.c[1]) / cam.f, np.ones_like(X)], -1)
    ray /= np.linalg.norm(ray, axis=-1, keepdims=True)
    for e in eyes:
        c = cam.R @ np.asarray(e) + cam.t
        b = ray @ c
        d = b * b - c @ c + 12.0 ** 2
        s = b - np.sqrt(np.maximum(d, 0))
        on = (d > 0) & (s * ray[..., 2] < depth)
        look = unit((s[..., None] * ray - c)) @ cam.R @ np.array([0, 0, 1.0])
        img[on] = np.where(look > 0.978, 0.04, np.where(look > 0.885, 0.2, 0.8))[on][:, None]
        depth[on] = 0
    return np.clip(img * 255, 0, 255).astype(np.uint8), hit, bary


def colours(shape):
    mean = {k: i for i, k in enumerate(("alin", "kasarasi", "sakak", "gozalti", "kazayagi", "burunsirti", "burunucu", "burunkanadi", "elmacik",
                                        "yanak", "oluk", "ustdudakderisi", "dudak", "cene"))}
    c = np.tile([0.82, 0.62, 0.52], (shape.count[3], 1))
    c[shape.region[shape.first] == mean["dudak"]] = [0.68, 0.32, 0.30]
    for side in "LR":  # a dark band along the brow line of the mesh
        line = shape.template[shape.weld[np.array(shape.info["curves"][f"kas_{side}"])]]
        line = line[np.abs(line[:, 0]) > 15]
        d = np.linalg.norm(shape.template[:, None] - line[None], axis=2).min(1)
        c = c * (1 - 0.8 * np.clip(1.6 - d / 3, 0, 1))[:, None]
    return c


def main():
    from PIL import Image
    shape, d = Shape(sys.argv[1]), detector(sys.argv[2])
    colour, x = colours(shape), shape.template
    gz = np.array([[32.4, 16.5, 74.5], [-32.4, 16.5, 74.5]])
    found, sheet = [[] for _ in range(478)], []
    for pitch in (-12, 0, 12):
        for yaw in (-50, -35, -20, -8, 8, 20, 35, 50):
            cam = Camera.look(yaw, pitch, 3000, (640, 700), target=(0, -30, 60))
            img, hit, bary = picture(shape, x, colour, cam, gz)
            p = detect(d, img, (0, 100))
            sheet.append(img[::2, ::2].copy())
            if p is None:
                print("no face", yaw, pitch)
                continue
            for i, (u, v, _) in enumerate(p):
                a, b = int(v), int(u)
                if 0 <= a < hit.shape[0] and 0 <= b < hit.shape[1] and hit[a, b] >= 0:
                    t = shape.tris[hit[a, b]]
                    found[i].append((hit[a, b], *bary[a, b], *(x[t] * bary[a, b][:, None]).sum(0)))
                    sheet[-1][min(349, a // 2), min(319, b // 2)] = (0, 255, 0)
    tri, w, spread = np.zeros(478, int), np.zeros((478, 3)), np.full(478, 99.0)
    for i, f in enumerate(found):
        if len(f) < 4:
            continue
        f = np.array(f)
        m = np.median(f[:, 4:], 0)
        e = np.linalg.norm(f[:, 4:] - m, axis=1)
        k = e.argmin()
        tri[i], w[i], spread[i] = int(f[k, 0]), f[k, 1:4], np.median(e)
    np.savez(sys.argv[3], tri=tri, weight=w, spread=spread)
    print("spread mm", np.quantile(spread[spread < 99], [0.1, 0.5, 0.9]).round(2), "missing", int((spread >= 99).sum()))
    if len(sys.argv) > 4:
        Image.fromarray(np.concatenate([np.concatenate(sheet[k * 8:k * 8 + 8], 1) for k in range(3)])).save(sys.argv[4])


if __name__ == "__main__":
    main()
