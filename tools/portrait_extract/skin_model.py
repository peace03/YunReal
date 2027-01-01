"""Skin reflectance of the renderer (two layers, melanin over blood) and its inverse.
Port of `deriRengi` in src/cizici/renk.ts of Nobody (MIT, see shaders/third_party/nobody/LICENSE.txt); the spectra are read from that file."""
import ast
import re
from pathlib import Path

import numpy as np

TO_RGB = np.array([[3.2404542, -1.5371385, -0.4985314], [-0.969266, 1.8760108, 0.041556], [0.0556434, -0.2040259, 1.0572252]])


def linear(c):
    c = np.asarray(c, float)
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055)


def lab(rgb):
    x = np.asarray(rgb) @ np.linalg.inv(TO_RGB).T / [0.95047, 1.0, 1.08883]
    f = np.where(x > 216 / 24389, np.cbrt(np.maximum(x, 1e-9)), (24389 / 27 * x + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


class Skin:
    LOW, HIGH = np.log([0.005, 0.001]), np.log([0.15, 0.15])  # range of ln melanin, ln blood in the table of the renderer

    def __init__(self, checkout, oxygen=0.8, n=128):
        text = (Path(checkout) / "src/cizici/renk.ts").read_text(encoding="utf-8")
        s = {k: np.array(ast.literal_eval(re.search(rf"const {k} = (\[[^\]]*\])", text).group(1))) for k in ("HBO2", "HB", "X", "Y", "Z", "D65")}
        self.s, self.n = s, n
        self.wave = 400.0 + 10 * np.arange(31)
        self.xyz = np.stack([s["X"], s["Y"], s["Z"]], 1) * s["D65"][:, None] / (s["Y"] * s["D65"]).sum()
        self.white = TO_RGB @ self.xyz.sum(0)
        self.set_oxygen(oxygen)

    def reflect(self, mel, blood, oxygen):
        mel, blood, oxygen = (np.asarray(v, float)[..., None] for v in (mel, blood, oxygen))
        w = self.wave
        base, S, m = 7.84e7 * w ** -3.255, 2.3 * (w / 500) ** -1.421, 6.6e10 * w ** -3.33
        Ke = 1.6 * (mel * m + (1 - mel) * base)
        Kd = 1.6 * (blood * 5.356e-4 * (oxygen * self.s["HBO2"] + (1 - oxygen) * self.s["HB"]) + (1 - blood) * base)
        f = 1 + Kd / S
        Rs = f - np.sqrt(f * f - 1)
        a = 1 + Ke / S
        q = np.sqrt(a * a - 1)
        x = q * S * 0.06
        p = a * np.sinh(x) + q * np.cosh(x)
        R1, T1 = np.sinh(x) / p, q / p
        R = R1 + T1 * T1 * Rs / (1 - R1 * Rs)
        return ((0.47 * R) / (1 - 0.53 * R)) @ self.xyz @ TO_RGB.T / self.white

    def set_oxygen(self, oxygen):
        n = self.n
        a, b = (np.exp(np.linspace(self.LOW[k], self.HIGH[k], n)) for k in (0, 1))
        self.table = np.log(np.maximum(self.reflect(a[None], b[:, None], np.full((n, n), oxygen)), 1e-4))  # [blood][melanin]

    def log(self, p):
        """ln reflectance and its slope by (ln melanin, ln blood); p[..., 2]"""
        h = (self.HIGH - self.LOW) / (self.n - 1)
        g = np.clip((p - self.LOW) / h, 0, self.n - 1.001)
        i = g.astype(int)
        f = g - i
        x, y, u, v = i[..., 0], i[..., 1], f[..., :1], f[..., 1:]
        t = self.table
        A, B, C, D = t[y, x], t[y, x + 1], t[y + 1, x], t[y + 1, x + 1]
        val = (A * (1 - u) + B * u) * (1 - v) + (C * (1 - u) + D * u) * v
        return val, np.stack([((B - A) * (1 - v) + (D - C) * v) / h[0], ((C - A) * (1 - u) + (D - B) * u) / h[1]], -1)

    def invert(self, colour, base, sigma_light, sigma_pigment, noise=0.015, rounds=6):
        """ln colour = ln light + ln reflectance(p). Returns ln light, p. The three unknowns of three channels are kept near 0 and `base`."""
        p = np.broadcast_to(np.asarray(base, float), colour.shape[:-1] + (2,)).copy()
        light = np.zeros(colour.shape[:-1])
        K = np.diag(np.r_[1 / sigma_light ** 2, np.broadcast_to(1 / np.asarray(sigma_pigment, float) ** 2, 2)])  # one number or one per pigment
        for _ in range(rounds):
            r, J = self.log(p)
            J = np.concatenate([np.ones(J.shape[:-1] + (1,)), J], -1)
            e = colour - r + (J[..., 1:] @ p[..., None])[..., 0]  # target of J (light, p)
            H = J.swapaxes(-1, -2) @ J / noise ** 2 + K
            g = (J.swapaxes(-1, -2) @ e[..., None])[..., 0] / noise ** 2 + np.array([0, base[0], base[1]]) @ K
            z = np.linalg.solve(H, g[..., None])[..., 0]
            light, p = z[..., 0], np.clip(z[..., 1:], self.LOW, self.HIGH)
        return light, p
