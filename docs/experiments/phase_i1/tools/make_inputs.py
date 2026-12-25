"""Own test inputs for pack:mesh-gen (no third-party sample images): RGBA renders of the repository's
CC0 android and of a procedural mushroom. numpy + pillow + trimesh (the mesh-gen env has them).

  <mesh-gen env>/python make_inputs.py <repo> <out dir>
"""
import os
import sys

import numpy as np
import trimesh
from PIL import Image

sys.path.insert(0, os.path.join(sys.argv[1], "packs", "garment", "tools"))
from body_measure import read_character  # noqa: E402


def render(parts, yaw, pitch, size=1024):
    """parts = [(vertices, faces, rgb)], orthographic, Lambert, transparent background."""
    cy, sy, cp, sp = np.cos(yaw), np.sin(yaw), np.cos(pitch), np.sin(pitch)
    rot = np.array([[1, 0, 0], [0, cp, -sp], [0, sp, cp]]) @ np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    all_v = np.concatenate([v for v, _, _ in parts]) @ rot.T
    lo, hi = all_v.min(0), all_v.max(0)
    scale, centre = 0.85 * size / max(hi[:2] - lo[:2]), (lo + hi) / 2
    img, depth = np.zeros((size, size, 4)), np.full((size, size), -1e30)
    light = np.array([0.4, 0.6, 0.7]) / np.linalg.norm([0.4, 0.6, 0.7])
    for v, f, color in parts:
        p = (v @ rot.T - centre) * scale
        p[:, 0] += size / 2
        p[:, 1] = size / 2 - p[:, 1]
        r = v @ rot.T
        normals = np.cross(r[f[:, 1]] - r[f[:, 0]], r[f[:, 2]] - r[f[:, 0]])
        vn = np.zeros_like(r)
        for k in range(3):
            np.add.at(vn, f[:, k], normals)
        vn /= np.linalg.norm(vn, axis=1, keepdims=True) + 1e-12
        for tri in f:
            t = p[tri]
            x0, y0 = np.maximum(np.floor(t[:, :2].min(0)).astype(int), 0)
            x1, y1 = np.minimum(np.ceil(t[:, :2].max(0)).astype(int), size - 1)
            area = (t[1, 0] - t[0, 0]) * (t[2, 1] - t[0, 1]) - (t[2, 0] - t[0, 0]) * (t[1, 1] - t[0, 1])
            if abs(area) < 1e-9 or x1 < x0 or y1 < y0:
                continue
            xs, ys = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
            w1 = ((xs - t[0, 0]) * (t[2, 1] - t[0, 1]) - (t[2, 0] - t[0, 0]) * (ys - t[0, 1])) / area
            w2 = ((t[1, 0] - t[0, 0]) * (ys - t[0, 1]) - (xs - t[0, 0]) * (t[1, 1] - t[0, 1])) / area
            w0 = 1 - w1 - w2
            z = w0 * t[0, 2] + w1 * t[1, 2] + w2 * t[2, 2]
            m = (w0 >= 0) & (w1 >= 0) & (w2 >= 0) & (z > depth[ys, xs])
            if not m.any():
                continue
            n = w0[m, None] * vn[tri[0]] + w1[m, None] * vn[tri[1]] + w2[m, None] * vn[tri[2]]
            lam = np.clip(n @ light / (np.linalg.norm(n, axis=1) + 1e-12), 0, 1)
            depth[ys[m], xs[m]] = z[m]
            img[ys[m], xs[m], :3] = np.asarray(color) * (0.35 + 0.65 * lam[:, None])
            img[ys[m], xs[m], 3] = 1
    return Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8), "RGBA").resize((768, 768), Image.LANCZOS)


def android(repo):
    v, _, _, _, _, _ = read_character(os.path.join(repo, "samples/skyline42/characters/skyline_android.glb"))
    path = os.path.join(repo, "samples/skyline42/characters/skyline_android.glb")
    mesh = trimesh.load(path, force="mesh", process=False)
    return [(np.asarray(mesh.vertices), np.asarray(mesh.faces), (0.75, 0.78, 0.84))]


def mushroom():
    stem = trimesh.creation.cylinder(radius=0.35, height=0.9, sections=48)
    stem.apply_transform(trimesh.transformations.rotation_matrix(np.pi / 2, [1, 0, 0]))
    stem.apply_translation([0, 0.45, 0])
    cap = trimesh.creation.icosphere(subdivisions=4, radius=0.8)
    cv = cap.vertices.copy()
    cv[:, 1] = np.where(cv[:, 1] > 0, cv[:, 1] * 0.75, cv[:, 1] * 0.12)
    cap_v = cv + [0, 0.9, 0]
    parts = [(np.asarray(stem.vertices), np.asarray(stem.faces), (0.93, 0.87, 0.72)),
             (cap_v, np.asarray(cap.faces), (0.82, 0.13, 0.1))]
    for d in [(0.0, 1.0, 0.15), (0.6, 0.6, 0.55), (-0.65, 0.65, 0.4), (0.2, 0.5, 0.85), (-0.2, 0.75, -0.6),
              (0.7, 0.55, -0.45), (-0.35, 0.35, 0.9)]:
        d = np.array(d) / np.linalg.norm(d)
        dot = trimesh.creation.icosphere(subdivisions=2, radius=0.13)
        at = d * [0.8, 0.6, 0.8] * 0.98 + [0, 0.9, 0]
        parts.append((dot.vertices + at, np.asarray(dot.faces), (0.97, 0.96, 0.9)))
    door = trimesh.creation.box((0.22, 0.34, 0.08))
    door.apply_translation([0, 0.17, 0.33])
    parts.append((np.asarray(door.vertices), np.asarray(door.faces), (0.45, 0.26, 0.12)))
    return parts


if __name__ == "__main__":
    os.makedirs(sys.argv[2], exist_ok=True)
    render(android(sys.argv[1]), 0.0, 0.0).save(os.path.join(sys.argv[2], "android_front.png"))
    render(mushroom(), 0.5, 0.3).save(os.path.join(sys.argv[2], "mushroom.png"))
