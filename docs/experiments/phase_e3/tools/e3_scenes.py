# Item 213 (Phase E3): procedural measurement scenes (no external assets), written to out/scenes
# (git-ignored):
#   terrain_splat8   1025^2 heightmap (1 m), 8 layers, two RGBA splat maps (the existing path)
#   terrain_control32 same heightmap, 32 layers, Terrain3D-style control map (.r32)
#   voxel            VoxelVolume (yr::noise terrain carved by caves), physics colliders
# Layers are 8 material families x 4 variants of value-noise textures (albedo + height in alpha);
# the splat scene uses variant 0 of each family, the control scene all 32 with per-texel base /
# overlay / blend from the same height / slope / noise rules.
#   python -P docs/experiments/phase_e3/tools/e3_scenes.py
import json
import os

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
E3 = os.path.dirname(HERE)
OUT = os.path.join(E3, "out", "scenes")
N = 1025  # heightmap samples per side (1 m)
TEX = 512
HEIGHT_SCALE = 80.0
FAMILIES = [  # (name, rgb, roughness of the look only)
    ("sand", (194, 178, 128)), ("grass", (86, 125, 48)), ("moss", (58, 84, 40)), ("dirt", (112, 84, 58)),
    ("clay", (150, 82, 56)), ("gravel", (118, 120, 124)), ("rock", (96, 92, 88)), ("snow", (232, 236, 242)),
]
VIEWS = {  # camera entities shared by the terrain scenes (terrain spans x, z in [-512, 512])
    "Cam": {"position": [-120.0, 70.0, 260.0], "rotation_euler_deg": [-18.0, -20.0, 0.0]},
    "CamNear": {"position": [40.0, 30.0, 60.0], "rotation_euler_deg": [-28.0, 35.0, 0.0]},
}


def value_noise(shape, cell, seed):
    rng = np.random.default_rng(seed)
    gy, gx = shape[0] // cell + 2, shape[1] // cell + 2
    g = rng.random((gy, gx), dtype=np.float32)
    y = np.arange(shape[0], dtype=np.float32) / cell
    x = np.arange(shape[1], dtype=np.float32) / cell
    y0, x0 = y.astype(int), x.astype(int)
    fy, fx = y - y0, x - x0
    fy, fx = fy * fy * (3 - 2 * fy), fx * fx * (3 - 2 * fx)
    a = g[y0][:, x0]
    b = g[y0][:, x0 + 1]
    c = g[y0 + 1][:, x0]
    d = g[y0 + 1][:, x0 + 1]
    top = a + (b - a) * fx[None, :]
    bot = c + (d - c) * fx[None, :]
    return top + (bot - top) * fy[:, None]


def fbm(shape, cell, octaves, seed):
    out = np.zeros(shape, np.float32)
    amp, total = 1.0, 0.0
    for o in range(octaves):
        c = max(cell >> o, 1)
        out += amp * value_noise(shape, c, seed + 31 * o)
        total += amp
        amp *= 0.5
    return out / total


def write_layers():
    names = []
    for f, (fam, rgb) in enumerate(FAMILIES):
        for v in range(4):
            idx = f * 4 + v
            n = fbm((TEX, TEX), 64 >> (v % 2), 5, 1000 + idx)
            h = fbm((TEX, TEX), 16, 3, 2000 + idx)
            tint = np.array(rgb, np.float32) * (0.82 + 0.12 * v) + np.array([6 * v - 9, 4 * (v % 3) - 4, -3 * v + 4])
            col = tint[None, None, :] * (0.7 + 0.6 * n[..., None])
            img = np.dstack([np.clip(col, 0, 255), np.clip(h * 255, 0, 255)]).astype(np.uint8)
            name = f"layer_{idx:02d}_{fam}{v}.png"
            Image.fromarray(img, "RGBA").save(os.path.join(OUT, name))
            names.append(name)
    return names


def write_heightmap():
    h = fbm((N, N), 256, 7, 7)
    h = np.clip((h - h.min()) / (h.max() - h.min()), 0, 1) ** 1.35
    q = np.round(h * 65535).astype("<u2")
    q.tofile(os.path.join(OUT, "height.r16"))
    return q.astype(np.float32) / 65535.0


def material_ids(h):
    """Per-sample base family, overlay family, overlay blend 0-255, variants (Terrain3D-style painting)."""
    gy, gx = np.gradient(h * HEIGHT_SCALE)
    slope = np.sqrt(gx * gx + gy * gy)
    n1 = fbm(h.shape, 96, 4, 11)
    n2 = fbm(h.shape, 48, 4, 12)
    n3 = fbm(h.shape, 24, 3, 13)
    base = np.select([h < 0.10, slope > 0.9, h > 0.72, n1 < 0.42, n1 < 0.5, n1 < 0.58], [0, 6, 7, 1, 2, 3], 4)
    base = np.where((base == 4) & (n2 > 0.55), 5, base)
    overlay = np.select([base == 0, base == 7, base == 6], [3, 6, 5], np.where(n2 > 0.5, 6, 1))
    blend = np.clip((n3 - 0.35) * 2.2, 0, 1) * np.clip(slope * 1.4, 0.25, 1)
    variant_b = (fbm(h.shape, 40, 2, 21) * 4).astype(int).clip(0, 3)
    variant_o = (fbm(h.shape, 33, 2, 22) * 4).astype(int).clip(0, 3)
    return base, overlay, (blend * 255).astype(np.uint32), variant_b, variant_o


def write_control_and_splats(h):
    base, overlay, blend, vb, vo = material_ids(h)
    bid = (base * 4 + vb).astype(np.uint32)
    oid = (overlay * 4 + vo).astype(np.uint32)
    control = (bid << 27) | (oid << 22) | (blend << 14)
    control.astype("<u4").tofile(os.path.join(OUT, "control.r32"))
    w = np.zeros((N, N, 8), np.float32)
    bw = 1.0 - blend.astype(np.float32) / 255.0
    for f in range(8):
        w[..., f] += np.where(base == f, bw, 0) + np.where(overlay == f, 1.0 - bw, 0)
    for m in range(2):
        Image.fromarray((np.clip(w[..., 4 * m:4 * m + 4], 0, 1) * 255).astype(np.uint8), "RGBA").save(
            os.path.join(OUT, f"splat{m}.png"))


def camera(name, tr):
    return {"id": name, "components": {"Transform": tr, "Camera": {"fov_deg": 60.0, "far_plane": 4000.0,
                                                                     "primary": name == "Cam"}}}


def common_entities():
    ents = [camera(k, v) for k, v in VIEWS.items()]
    ents.append({"id": "Sun", "components": {"Transform": {"rotation_euler_deg": [-38.0, 40.0, 0.0]},
                                             "DirectionalLight": {"intensity_lux": 90000.0, "cast_shadows": True}}})
    return ents


def terrain_scene(layers, extra):
    terrain = {"heightmap": "height.r16", "heightmap_width": N, "heightmap_height": N, "sample_spacing_m": 1.0,
               "height_scale": HEIGHT_SCALE, "height_offset": 0.0,
               "layers": [{"albedo": l, "tiling_m": 4.0} for l in layers], **extra}
    ents = common_entities()
    ents.append({"id": "Ground", "components": {"Transform": {"position": [-512.0, -20.0, -512.0]},
                                                "Terrain": terrain}})
    return {"version": "1.0", "entities": ents}


def voxel_scene(splat_layers):
    """Standalone voxel ground (entities[3] = Caves) plus a hidden clipmap Terrain (entities[4] = Ground,
    same view, heights -16..16 m like the voxel terrain) for the existing-path comparison."""
    ents = [camera("Cam", {"position": [0.0, 34.0, 46.0], "rotation_euler_deg": [-24.0, 0.0, 0.0]}),
            camera("CamNear", {"position": [4.0, 22.0, 50.0], "rotation_euler_deg": [-38.0, 8.0, 0.0]})]
    ents.append({"id": "Sun", "components": {"Transform": {"rotation_euler_deg": [-38.0, 40.0, 0.0]},
                                             "DirectionalLight": {"intensity_lux": 90000.0, "cast_shadows": True}}})
    ents.append({"id": "Caves", "components": {"VoxelVolume": {"shape": "terrain", "view_distance_m": 128,
                                                                "lod_count": 3, "workers": 2,
                                                                "cave_threshold": 0.5, "cave_depth_m": 24}}})
    ents.append({"id": "Ground", "components": {
        "Transform": {"position": [-512.0, -16.0, -512.0]},
        "Terrain": {"heightmap": "height.r16", "heightmap_width": N, "heightmap_height": N, "sample_spacing_m": 1.0,
                    "height_scale": 32.0, "height_offset": 0.0, "visible": False, "generate_collider": False,
                    "layers": [{"albedo": l, "tiling_m": 4.0} for l in splat_layers],
                    "splatmaps": ["splat0.png", "splat1.png"], "cliff_layer": 6}}})
    return {"version": "1.0", "entities": ents}


def overlay_scene(splat_layers, h):
    """The 8-layer terrain with a voxel rock mass (blob, entities[4] = Rock) in front of CamNear."""
    doc = terrain_scene(splat_layers, {"splatmaps": ["splat0.png", "splat1.png"], "cliff_layer": 6})
    x, z = 8.0, 14.0
    ground = float(h[int(z) + 512, int(x) + 512]) * HEIGHT_SCALE - 20.0
    doc["entities"].append({"id": "Rock", "components": {"VoxelVolume": {
        "shape": "blob", "blob_center": [x, ground + 4.0, z], "blob_radius_m": 14.0, "blob_noise_m": 3.0,
        "view_distance_m": 128, "lod_count": 3, "workers": 2, "y_range_m": [ground - 32.0, ground + 32.0]}}})
    return doc


def main():
    os.makedirs(OUT, exist_ok=True)
    layers = write_layers()
    h = write_heightmap()
    write_control_and_splats(h)
    splat_layers = [layers[f * 4] for f in range(8)]
    scenes = {
        "terrain_splat8": terrain_scene(splat_layers, {"splatmaps": ["splat0.png", "splat1.png"], "cliff_layer": 6}),
        "terrain_control32": terrain_scene(layers, {"control_map": "control.r32", "cliff_layer": 24}),
        "voxel": voxel_scene(splat_layers),
        "terrain_overlay": overlay_scene(splat_layers, h),
    }
    for name, doc in scenes.items():
        with open(os.path.join(OUT, f"{name}.yun.scene.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(doc, f, indent=1)
    print("scenes in", OUT)


if __name__ == "__main__":
    main()
