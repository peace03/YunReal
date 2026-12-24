"""Writes the terrain of samples/grass/biome_demo.yun.scene.json (deterministic, original data).
   python make_demo_terrain.py  ->  samples/grass/demo_height.r16 (257 x 257), demo_soil.jpg"""
import os

import numpy as np
from PIL import Image

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "..", "samples", "grass")


def noise(n, cells, rng, tile=False):
    g = rng.random((cells + 1, cells + 1))
    if tile:
        g[-1], g[:, -1] = g[0], g[:, 0]
        g[-1, -1] = g[0, 0]
    t = np.linspace(0, cells, n, endpoint=False)
    i = t.astype(int)
    f = t - i
    f = f * f * (3 - 2 * f)
    a = g[np.ix_(i, i)] * (1 - f)[None] + g[np.ix_(i, i + 1)] * f[None]
    b = g[np.ix_(i + 1, i)] * (1 - f)[None] + g[np.ix_(i + 1, i + 1)] * f[None]
    return a * (1 - f)[:, None] + b * f[:, None]


rng = np.random.default_rng(7)
h = 0.6 * noise(257, 5, rng) + 0.3 * noise(257, 11, rng) + 0.1 * noise(257, 23, rng)
(np.clip(h, 0, 1) * 65535).astype("<u2").tofile(os.path.join(OUT, "demo_height.r16"))
m = (0.5 * noise(512, 16, rng, True) + 0.3 * noise(512, 64, rng, True) + 0.2 * rng.random((512, 512)))[..., None]
soil = np.array([74, 60, 40]) * (1 - m) + np.array([104, 96, 58]) * m
Image.fromarray(soil.astype(np.uint8)).save(os.path.join(OUT, "demo_soil.jpg"), quality=88)
