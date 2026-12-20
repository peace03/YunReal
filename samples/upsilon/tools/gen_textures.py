"""Item 195 (Phase C2): self-generated (CC0-equivalent, no third-party input) PBR textures for the
Upsilon v2 hard-surface kit: hull panels (seams, rivets, grime, rust runs) and floor grating.
Writes samples/upsilon/textures/*.png. Deterministic (fixed seeds).
Run: python samples/upsilon/tools/gen_textures.py
"""
import pathlib

import numpy as np
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[1]
OUT = ROOT / "textures"
N = 512
rng = np.random.default_rng(195)


def fbm(n, octaves=5, seed=0):
    r = np.random.default_rng(seed)
    acc = np.zeros((n, n))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        k = 4 * 2 ** o
        g = r.random((k + 1, k + 1))
        y = np.linspace(0, k, n, endpoint=False)
        i = y.astype(int)
        f = y - i
        f = f * f * (3 - 2 * f)
        a = g[i][:, i] * (1 - f)[None, :] + g[i][:, i + 1] * f[None, :]
        b = g[i + 1][:, i] * (1 - f)[None, :] + g[i + 1][:, i + 1] * f[None, :]
        acc += amp * (a * (1 - f)[:, None] + b * f[:, None])
        tot += amp
        amp *= 0.5
    return acc / tot


def normal_from_height(h, strength):
    dx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * strength
    dy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * strength
    n = np.stack([-dx, dy, np.ones_like(h)], -1)  # +Y up in the texture (OpenGL / glTF convention)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return ((n * 0.5 + 0.5) * 255).astype(np.uint8)


def save(name, arr):
    OUT.mkdir(exist_ok=True)
    Image.fromarray(arr).save(OUT / f"{name}.png", optimize=True)


def srgb8(lin):
    lin = np.clip(lin, 0, 1)
    s = np.where(lin <= 0.0031308, lin * 12.92, 1.055 * lin ** (1 / 2.4) - 0.055)
    return (s * 255 + 0.5).astype(np.uint8)


# ---- Hull panel: 1 tile = 1 m (box-projected recipe UVs) -----------------------------------------
y, x = np.mgrid[0:N, 0:N] / N
seam = np.minimum(np.minimum(x % 0.5, 0.5 - x % 0.5), np.minimum(y % 1.0, 1.0 - y % 1.0))
groove = np.clip(1 - seam / 0.006, 0, 1)
rivets = np.zeros((N, N))
for cx in np.arange(0.03, 1.0, 0.0625):
    for cy in (0.03, 0.47, 0.53, 0.97):
        d = np.sqrt((x - cx) ** 2 + (y - cy) ** 2)
        rivets = np.maximum(rivets, np.clip(1 - d / 0.008, 0, 1))
grime = fbm(N, 5, 1)
height = 0.5 - 0.5 * groove + 0.6 * np.sqrt(rivets) + 0.04 * fbm(N, 6, 2)
# Rust runs: a few rivets bleed a narrow, noisy streak downwards (image row 0 = top).
streak_noise = fbm(N, 4, 3)
rust = np.zeros((N, N))
for cx in np.arange(0.03, 1.0, 0.0625):
    for cy in (0.03, 0.53):
        if rng.random() > 0.35:
            continue
        length = 0.12 + 0.3 * rng.random()
        wob = 0.004 * np.sin(y * 40 + rng.random() * 6)
        width = 0.004 + 0.006 * np.clip((y - cy) / length, 0, 1)
        across = np.clip(1 - np.abs(x - cx - wob) / width, 0, 1)
        along = np.clip(1 - (y - cy) / length, 0, 1) * (y > cy)
        rust = np.maximum(rust, across * along ** 1.3 * (0.6 + 0.6 * streak_noise))
rust = np.clip(rust, 0, 1)
steel = np.array([0.17, 0.185, 0.2])
rust_c = np.array([0.2, 0.085, 0.035])
grime_c = np.array([0.05, 0.05, 0.045])
alb = steel[None, None] * (0.85 + 0.3 * (grime[..., None] - 0.5))
alb = alb * (1 - 0.55 * groove[..., None]) * (1 - 0.15 * rivets[..., None])
g = (np.clip((grime - 0.5) * 2.0, 0, 1) * (0.4 + 0.6 * y))[..., None] * 0.7  # grime gathers low
alb = alb * (1 - g) + grime_c * g
alb = alb * (1 - rust[..., None]) + rust_c * rust[..., None]
save("hull_panel_albedo", srgb8(alb))
save("hull_panel_normal", normal_from_height(height, 3.0))
rough = np.clip(0.42 + 0.25 * g[..., 0] + 0.4 * rust + 0.15 * groove + 0.06 * (fbm(N, 6, 4) - 0.5), 0.05, 1)
metal = np.clip(1 - 0.85 * rust - 0.4 * g[..., 0], 0, 1)
mr = np.stack([np.full((N, N), 255), (rough * 255).astype(np.uint8), (metal * 255).astype(np.uint8)], -1).astype(np.uint8)
save("hull_panel_mr", mr)

# ---- Floor grating: slots 4 per metre, dark voids, worn bright edges ------------------------------
slot_x = (x * 8) % 1.0
slot_y = (y * 2) % 1.0
bar = (np.abs(slot_x - 0.5) > 0.32) | (np.abs(slot_y - 0.5) > 0.44)
h = np.where(bar, 1.0, 0.0)
h = np.array(Image.fromarray((h * 255).astype(np.uint8)).resize((N, N), Image.BILINEAR)) / 255.0
wear = np.clip((h - 0.5) * 2, 0, 1) * (fbm(N, 5, 5) > 0.5)
floor = np.array([0.09, 0.095, 0.1])
alb = floor[None, None] * (0.6 + 0.5 * h[..., None]) + 0.12 * wear[..., None]
alb = alb * (1 - 0.85 * (1 - h)[..., None])  # voids read near black
save("floor_grate_albedo", srgb8(alb))
save("floor_grate_normal", normal_from_height(h, 6.0))
rough = np.clip(0.6 - 0.25 * wear + 0.3 * (1 - h), 0.05, 1)
mr = np.stack([np.full((N, N), 255), (rough * 255).astype(np.uint8), np.full((N, N), 200)], -1).astype(np.uint8)
save("floor_grate_mr", mr)
print("wrote", sorted(p.name for p in OUT.glob("*.png")))
