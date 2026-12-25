"""Generates the "industrial" PBR trim sheet (albedo, normal, ORM) from scratch with numpy.

No photo, scan or third-party texture goes in; the output is released as CC0-1.0.
    python -P samples/trim_sheets/industrial/make_industrial.py
Writes industrial_{albedo,normal,orm}.jpg and trim_sheet.json next to this file. The normal map is
OpenGL (+Y up); ORM packs AO in R, roughness in G, metallic in B. Every strip tiles along U.
"""
import json
import pathlib

import numpy as np
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
W = H = 2048
TPM = 512.0          # texels per meter: the sheet is 4 m wide
GUTTER = 8
rng = np.random.default_rng(20261225)

# role, rows, pattern pitch in px (0 = whole sheet)
STRIPS = [("wall_panel", 768, 512), ("floor_panel", 512, 512), ("vent", 192, 256), ("baseboard", 128, 0),
          ("door_frame", 96, 256), ("pipe", 96, 1024), ("bolt_strip", 80, 128), ("bevel_edge", 48, 0)]


def noise(h, w, cell_y, cell_x, octaves=4):
    """Value noise that wraps along x (the strips tile in U)."""
    out = np.zeros((h, w), np.float32)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        ny = max(int(np.ceil(h * 2 ** o / cell_y)), 1) + 2
        nx = max(int(round(w * 2 ** o / cell_x)), 1)
        g = rng.random((ny, nx), np.float32)
        y = np.arange(h) * 2 ** o / cell_y
        x = np.arange(w) * nx / w
        y0, x0 = np.minimum(y.astype(int), ny - 2), x.astype(int) % nx
        fy, fx = (y - np.floor(y))[:, None], (x - np.floor(x))[None, :]
        fy, fx = fy * fy * (3 - 2 * fy), fx * fx * (3 - 2 * fx)
        x1 = (x0 + 1) % nx
        a = g[y0][:, x0] * (1 - fx) + g[y0][:, x1] * fx
        b = g[y0 + 1][:, x0] * (1 - fx) + g[y0 + 1][:, x1] * fx
        out += amp * (a * (1 - fy) + b * fy)
        total += amp
        amp *= 0.5
    return out / total


def smooth(d, w):
    t = np.clip(d / w, 0, 1)
    return t * t * (3 - 2 * t)


def wrap_dx(x, c):
    return (x - c + W / 2) % W - W / 2


class Strip:
    """Height in pixels (relief), painted colour, paint wear and dirt of one strip."""

    def __init__(self, h, color, rough, metal=0.0):
        self.h = h
        self.y, self.x = np.mgrid[0:h, 0:W].astype(np.float32)
        self.height = np.zeros((h, W), np.float32)
        self.color = np.ones((h, W, 3), np.float32) * np.array(color, np.float32)
        self.rough = np.full((h, W), rough, np.float32)
        self.metal = np.full((h, W), metal, np.float32)

    def panel(self, x0, y0, x1, y1, bevel, depth, radius=10.0):
        """Rounded rectangle raised by `depth`; returns its coverage mask."""
        cx, cy, hx, hy = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2
        qx = np.abs(wrap_dx(self.x, cx)) - hx + radius
        qy = np.abs(self.y - cy) - hy + radius
        d = -(np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - radius)
        m = smooth(d, bevel)
        self.height += depth * m
        return m

    def bolt(self, cx, cy, r=7.0, depth=3.5):
        d = np.hypot(wrap_dx(self.x, cx), self.y - cy)
        ring = smooth(r + 4 - d, 2.0) - smooth(r + 1.5 - d, 1.5)
        dome = np.sqrt(np.clip(1 - (d / r) ** 2, 0, 1))
        self.height += depth * dome - 1.2 * ring
        m = smooth(r - d, 1.0)[..., None]
        self.color = self.color * (1 - m) + np.array([0.42, 0.42, 0.43], np.float32) * m
        self.metal = np.maximum(self.metal, m[..., 0])
        self.rough = self.rough * (1 - m[..., 0]) + 0.42 * m[..., 0]

    def tint(self, mask, color, rough=None, metal=None):
        m = mask[..., None]
        self.color = self.color * (1 - m) + np.array(color, np.float32) * m
        if rough is not None:
            self.rough = self.rough * (1 - mask) + rough * mask
        if metal is not None:
            self.metal = self.metal * (1 - mask) + metal * mask

    def finish(self, wear):
        """Edge wear to bare steel, cavity dirt, brushed roughness, tone variation."""
        blur = self.height.copy()
        for axis, wrap in ((1, True), (0, False)):
            k = 6
            pad = np.pad(blur, [(k, k) if axis == 0 else (0, 0), (k, k) if axis == 1 else (0, 0)],
                         mode="wrap" if wrap else "edge")
            c = np.cumsum(np.insert(pad, 0, 0, axis=axis), axis=axis)
            n = 2 * k + 1
            blur = (np.take(c, range(n, c.shape[axis]), axis) - np.take(c, range(0, c.shape[axis] - n), axis)) / n
        curv = self.height - blur
        n1, n2 = noise(self.h, W, 40, 40), noise(self.h, W, 180, 260)
        fine = noise(self.h, W, 3, 60, 2)
        edge = np.clip(curv * 1.1, 0, 1) * smooth(n1 - 0.42, 0.18) * wear
        self.tint(edge, [0.46, 0.45, 0.44], 0.36, 1.0)
        cavity = np.clip(-curv * 0.6, 0, 1)
        self.color *= (1 - 0.5 * cavity)[..., None]
        self.color *= (0.9 + 0.2 * n2)[..., None] * (0.97 + 0.06 * fine)[..., None]
        self.rough = self.rough + 0.14 * (n2 - 0.5) + 0.08 * (fine - 0.5) + 0.15 * cavity
        self.ao = 1 - 0.55 * cavity
        self.height += 0.25 * (n1 - 0.5) + 0.12 * (fine - 0.5)
        return self


def wall():
    s = Strip(768, [0.47, 0.49, 0.50], 0.58)
    for i in range(4):
        x = i * 512
        s.panel(x + 5, 6, x + 507, 762, 5, 5.0)
        m = s.panel(x + 40, 60, x + 472, 420, 7, 3.0)
        s.tint(m * 0.65, [0.56, 0.57, 0.57])
        low = s.panel(x + 40, 470, x + 472, 708, 7, -4.0 if i % 2 else 3.0)
        s.tint(low * 0.8, [0.33, 0.37, 0.40])
        for bx in (22, 490):
            for by in (24, 256, 446, 744):
                s.bolt(x + bx, by)
    # One stencilled hazard band and one access hatch give the row shifts something to move.
    stripe = (((s.x + s.y) // 28) % 2) * ((s.x > 1080) & (s.x < 1480) & (s.y > 660) & (s.y < 692))
    s.tint(stripe.astype(np.float32), [0.80, 0.55, 0.08], 0.5)
    hatch = s.panel(1536 + 150, 510, 1536 + 362, 668, 5, 5.0, 24)
    s.tint(hatch * 0.9, [0.62, 0.40, 0.13])
    return s.finish(0.9)


def floor():
    s = Strip(512, [0.25, 0.26, 0.27], 0.62, 0.0)
    for i in range(4):
        s.panel(i * 512 + 4, 4, i * 512 + 508, 508, 4, 4.0, 6)
    u, v = (s.x + s.y) / 45.2548, (s.x - s.y) / 45.2548  # diamond tread, 64 px period
    a, b = u - np.floor(u) - 0.5, v - np.floor(v) - 0.5
    flip = (np.floor(u) + np.floor(v)) % 2 == 0
    d = np.where(flip, np.hypot(a / 0.42, b / 0.12), np.hypot(a / 0.12, b / 0.42))
    inside = smooth(np.minimum(np.minimum(s.y, 511 - s.y), np.minimum(s.x % 512, 511 - s.x % 512)) - 26, 6)
    tread = smooth(1 - d, 0.35) * inside
    s.height += 2.2 * tread
    s.tint(tread * 0.55, [0.40, 0.40, 0.40], 0.44, 0.8)
    for i in range(4):
        for bx in (18, 494):
            for by in (18, 494):
                s.bolt(i * 512 + bx, by, 6)
    return s.finish(1.0)


def vent():
    s = Strip(192, [0.40, 0.42, 0.43], 0.5)
    for i in range(8):
        x = i * 256
        s.panel(x + 3, 3, x + 253, 189, 4, 4.0)
        in_x = np.abs(wrap_dx(s.x, x + 128)) < 96
        in_y = (s.y >= 30) & (s.y < 162)
        t = ((s.y - 30) % 22) / 22
        slot = (in_x & in_y).astype(np.float32)
        s.height += slot * (-9 + 9 * smooth(t, 0.75))
        s.tint(slot * smooth(0.45 - t, 0.3), [0.03, 0.03, 0.035], 0.85, 0.0)
        for bx in (16, 240):
            for by in (16, 176):
                s.bolt(x + bx, by, 5, 2.5)
    return s.finish(0.8)


def baseboard():
    s = Strip(128, [0.12, 0.13, 0.14], 0.48)
    s.height += 4 * smooth(s.y - 4, 5) - 3 * smooth(5 - np.abs(s.y - 34), 4) + 3 * smooth(s.y - 96, 8)
    return s.finish(1.0)


def door():
    s = Strip(96, [0.66, 0.42, 0.09], 0.46)
    s.height += 5 * smooth(np.minimum(s.y - 3, 92 - s.y), 5) - 3 * smooth(8 - np.abs(s.y - 48), 4)
    s.tint(smooth(7 - np.abs(s.y - 48), 2), [0.10, 0.10, 0.10], 0.6)
    for i in range(8):
        s.bolt(i * 256 + 128, 20, 5, 2.5)
        s.bolt(i * 256 + 128, 76, 5, 2.5)
    return s.finish(1.2)


def pipe():
    s = Strip(96, [0.50, 0.27, 0.12], 0.38, 0.0)
    for c in (0, 1024):
        d = np.abs(wrap_dx(s.x, c + 512))
        m = smooth(26 - d, 4)
        s.height += 4 * m
        s.tint(m, [0.45, 0.45, 0.46], 0.34, 1.0)
        s.tint(smooth(30 - np.abs(wrap_dx(s.x, c + 200)), 2), [0.78, 0.78, 0.74], 0.5)
    r = s.finish(0.7)
    return r


def bolts():
    s = Strip(80, [0.30, 0.31, 0.33], 0.44, 0.0)
    s.height += 4 * smooth(np.minimum(s.y - 3, 76 - s.y), 5)
    for i in range(16):
        s.bolt(i * 128 + 64, 40, 9, 4.5)
    return s.finish(1.0)


def bevel():
    s = Strip(48, [0.38, 0.39, 0.40], 0.42, 0.0)
    worn = smooth(noise(48, W, 24, 70) - 0.38, 0.2)
    s.tint(worn, [0.50, 0.49, 0.48], 0.32, 1.0)
    return s.finish(0.5)


def main():
    made = [wall(), floor(), vent(), baseboard(), door(), pipe(), bolts(), bevel()]
    color = np.zeros((H, W, 3), np.float32)
    height = np.zeros((H, W), np.float32)
    orm = np.zeros((H, W, 3), np.float32)
    normal = np.zeros((H, W, 3), np.float32)
    strips, y = [], 0
    for (role, rows, pitch), s in zip(STRIPS, made):
        assert s.h == rows
        # Relief per strip, so a neighbour's edge never leaks into the gradient.
        dx = (np.roll(s.height, -1, 1) - np.roll(s.height, 1, 1)) * 0.5
        dy = np.gradient(s.height, axis=0)
        n = np.dstack([-dx, dy, np.ones_like(dx)])  # +Y up while rows run down
        n /= np.linalg.norm(n, axis=2, keepdims=True)
        pad = [(GUTTER, GUTTER), (0, 0)]
        rows_all = slice(y, y + rows + 2 * GUTTER)
        color[rows_all] = np.pad(s.color, pad + [(0, 0)], mode="edge")
        normal[rows_all] = np.pad(n, pad + [(0, 0)], mode="edge")
        packed = np.dstack([s.ao, np.clip(s.rough, 0.08, 1), np.clip(s.metal, 0, 1)])
        orm[rows_all] = np.pad(packed, pad + [(0, 0)], mode="edge")
        top = y + GUTTER
        strips.append({"id": role, "role": role, "v_min": top / H, "v_max": (top + rows) / H, "pitch_m": pitch / TPM})
        y += rows + 2 * GUTTER
    assert y == H, y
    srgb = np.where(color <= 0.0031308, color * 12.92, 1.055 * np.clip(color, 1e-6, 1) ** (1 / 2.4) - 0.055)
    for name, data, quality in (("albedo", srgb, 90), ("normal", normal * 0.5 + 0.5, 93), ("orm", orm, 90)):
        img = Image.fromarray((np.clip(data, 0, 1) * 255 + 0.5).astype(np.uint8))
        img.save(HERE / f"industrial_{name}.jpg", quality=quality, subsampling=0)
    orm_file = "industrial_orm.jpg"
    sheet = {
        "version": "1.0", "name": "industrial", "texture_size": [W, H], "texels_per_meter": TPM, "gutter_px": GUTTER,
        "material": "industrial.yun.mat.json",
        "maps": {"albedo": {"path": "industrial_albedo.jpg", "channel": ""},
                 "normal": {"path": "industrial_normal.jpg", "channel": ""},
                 "roughness": {"path": orm_file, "channel": "g"}, "metallic": {"path": orm_file, "channel": "b"},
                 "ao": {"path": orm_file, "channel": "r"}},
        "license": {"spdx": "CC0-1.0", "author": "YunReal", "source": "procedural: make_industrial.py (numpy, no input images)"},
        "strips": strips}
    (HERE / "trim_sheet.json").write_text(json.dumps(sheet, indent=2) + "\n", encoding="utf-8", newline="\n")
    material = {"version": "1.0", "shader": "pbr_deferred", "alpha_mode": "OPAQUE", "double_sided": False,
                "scalars": {"metallic": 1.0, "roughness": 1.0},
                "vectors": {"base_color": [1, 1, 1, 1]},
                "textures": {"albedo": {"path": "industrial_albedo.jpg", "color_space": "srgb"},
                             "normal": {"path": "industrial_normal.jpg", "color_space": "linear"},
                             "metallic_roughness": {"path": orm_file, "color_space": "linear"},
                             "occlusion": {"path": orm_file, "color_space": "linear"}}}
    (HERE / "industrial.yun.mat.json").write_text(json.dumps(material, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
