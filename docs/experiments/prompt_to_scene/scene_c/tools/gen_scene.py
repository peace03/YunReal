# Path C scene: path A's layout (terrain, lake, cabin spot, player, sky) re-dressed with the CC0
# Poly Haven assets prepared by process_assets.py. Deterministic.
#   python -P tools/gen_scene.py   -> terrain/*, materials/*, forest_cabin_c.yun.scene.json
import json
import math
import os
import shutil
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SCENE_A = os.path.join(os.path.dirname(ROOT), "scene_a")
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(SCENE_A, "tools"))
import gen_assets as A  # noqa: E402  (path A layout: heightmap, splat, path, lake)

TER = os.path.join(ROOT, "terrain")
MAT = os.path.join(ROOT, "materials")
for d in (TER, MAT, os.path.join(ROOT, "scripts"), os.path.join(ROOT, "vfx")):
    os.makedirs(d, exist_ok=True)
A.TER = TER  # write path A's terrain maps into scene_c/terrain

CABIN, START, LAKE, ORIGIN = A.CABIN, A.START, A.LAKE, A.ORIGIN
CABIN_YAW = -20.0
CHIMNEY_TOP = (1.8, 5.0, -0.9)  # build_cabin report (cabin local)


def foliage_mask():
    """Denser undergrowth right up to the cabin walls and path edges (the concept is lush)."""
    n = A.FINE_N
    xs = ORIGIN[0] + np.arange(n)
    zs = ORIGIN[1] + np.arange(n)
    X, Z = np.meshgrid(xs, zs)
    splat = np.asarray(Image.open(os.path.join(TER, "splat.png")), np.float32) / 255.0
    m = np.asarray(Image.open(os.path.join(TER, "foliage_mask.png"))).copy()
    pd = np.full_like(X, 1e9)
    for a, b in zip(A.PATH[:-1], A.PATH[1:]):
        pd = np.minimum(pd, A.seg_dist(X, Z, a, b))
    # distance to the cabin footprint rectangle (cabin local frame)
    a = math.radians(-CABIN_YAW)
    lx = (X - CABIN[0]) * math.cos(a) - (Z - CABIN[1]) * math.sin(a)
    lz = (X - CABIN[0]) * math.sin(a) + (Z - CABIN[1]) * math.cos(a)
    dx = np.maximum(np.abs(lx) - 3.6, 0)
    dz = np.maximum(np.abs(lz) - 2.4, 0)
    dbox = np.hypot(dx, dz)
    porch = np.hypot(lx + 2.2, lz - 3.6) < 2.2
    dcab = np.hypot(X - CABIN[0], Z - CABIN[1])
    # gravel only on the path and a 0.8 m drip line around the walls (path A had a 6 m gravel pad)
    keep_g = np.maximum(1.0 - A.smoothstep(1.2, 1.8, pd), 1.0 - A.smoothstep(0.5, 0.9, dbox))
    moved = splat[..., 1] * (1.0 - keep_g)
    splat[..., 1] -= moved
    splat[..., 0] += moved
    under = (splat[..., 0] + 0.5 * splat[..., 3]) * A.smoothstep(0.6, 1.1, dbox) * A.smoothstep(1.3, 1.9, pd)
    under *= (1.0 - porch) * (1.0 - A.smoothstep(120.0, 160.0, dcab))
    m[..., 1] = (np.clip(under, 0, 1) * 255).astype(np.uint8)
    hm = np.fromfile(os.path.join(TER, "height.r16"), "<u2").reshape(A.HM_N, A.HM_N).astype(np.float32)
    hm = A.H_OFFSET + A.H_SCALE * hm / 65535.0
    # far mountains: blur the heightmap (path A's 2 m ridge noise showed as lit facets at 1 km)
    dc2 = dcab[::2, ::2][: A.HM_N, : A.HM_N]
    blur = hm.copy()
    for _ in range(3):
        for ax in (0, 1):
            acc = np.zeros_like(blur)
            for k in range(-6, 7):
                acc += np.roll(blur, k, ax)
            blur = acc / 13.0
    wb = A.smoothstep(220.0, 380.0, dc2)
    hm2 = hm * (1 - wb) + blur * wb
    norm = np.clip((hm2 - A.H_OFFSET) / A.H_SCALE, 0, 1)
    (norm * 65535.0 + 0.5).astype("<u2").tofile(os.path.join(TER, "height.r16"))
    # forested mountainsides (impostor range): trees on moderate slopes above the lake shore, far from the cabin
    # (slope from the blurred heights: unblurred ridge noise left bare, bright lines on the slopes)
    gy_, gx_ = np.gradient(hm2, A.SPACING)
    slope = np.repeat(np.repeat(np.hypot(gx_, gy_), 2, 0), 2, 1)[:n, :n]
    hh = np.repeat(np.repeat(hm2, 2, 0), 2, 1)[:n, :n]
    mtn = A.smoothstep(170.0, 260.0, dcab) * (1.0 - A.smoothstep(1.1, 1.4, slope)) * A.smoothstep(3.0, 8.0, hh) \
        * (1.0 - A.smoothstep(480.0, 560.0, hh))
    m[..., 0] = np.maximum(m[..., 0], (np.clip(mtn, 0, 1) * 255).astype(np.uint8))
    Image.fromarray(m, "RGBA").save(os.path.join(TER, "foliage_mask.png"))
    # splat: far slopes are forest floor (path A's bare rock faces showed the terrain facets), rock only on peaks
    sp = (splat * 255).astype(np.float32)
    far_rock = sp[..., 2] * (A.smoothstep(150.0, 260.0, dcab) * (1.0 - A.smoothstep(560.0, 640.0, hh)))
    sp[..., 2] -= far_rock
    sp[..., 0] += far_rock
    Image.fromarray(np.clip(sp + 0.5, 0, 255).astype(np.uint8), "RGBA").save(os.path.join(TER, "splat.png"))
    # macro colour: mountainsides read as dark conifer forest, not bare rock
    macro = np.asarray(Image.open(os.path.join(TER, "macro.png")).convert("RGB"), np.float32) / 255.0
    forest = np.array([0.16, 0.20, 0.13], np.float32)
    w = (A.smoothstep(60.0, 200.0, dcab) * (1.0 - A.smoothstep(500.0, 620.0, hh)))[..., None] * 0.85
    macro = macro * (1 - w) + forest * w
    Image.fromarray((macro * 255).astype(np.uint8), "RGB").convert("RGBA").save(os.path.join(TER, "macro.png"))


def write_mat(name, doc):
    with open(os.path.join(MAT, name), "w", encoding="utf-8", newline="\n") as fh:
        json.dump(doc, fh, indent=1)
    return f"materials/{name}"


def hero_trees(height_at):
    pts = A.hero_trees(height_at)  # path A positions (70), same clearing and lake view corridor
    # concept framing: big trunks left-foreground and right of the cabin
    pts += [(-3.6, 0.6, 0.35), (-9.5, 6.5, 1.15), (14.5, 4.0, 1.2), (17.0, -9.0, 1.25), (-12.0, 20.0, 1.1)]
    return pts


def build(height_at):
    gy = height_at(*CABIN)
    trees = hero_trees(height_at)
    tw = write_mat("twig.yun.mat.json", {"scalars": {"translucency": 0.55, "roughness": 0.75}, "vectors": {"base_color": [0.5, 0.68, 0.55, 1.0]}})
    leaf = write_mat("leaf.yun.mat.json", {"scalars": {"translucency": 0.6}})
    ents = []
    ents.append({"id": "player", "components": {
        "Transform": {"position": [START[0], height_at(*START) + 1.65, START[1]], "rotation_euler_deg": [3.0, -5.0, 0.0]},
        "Camera": {"fov_deg": 62.0, "near_plane": 0.08, "far_plane": 4000.0, "primary": True},
        "CharacterController": {"radius": 0.3, "height": 1.75, "eye_height": 1.6, "max_slope_deg": 40.0, "step_height": 0.3},
        "ScriptComponent": {"module_path": "scripts/fp_walker.ts", "props_json": "{}"},
        "AudioListener": {}}})
    ents.append({"id": "review_cam", "components": {
        "Transform": {"position": [-2.5, 4.0, 5.0], "rotation_euler_deg": [3.0, -28.0, 0.0]},
        "Camera": {"fov_deg": 60.0, "near_plane": 0.1, "far_plane": 4000.0, "primary": False}}})
    ents.append({"id": "sun", "components": {
        "Transform": {"rotation_euler_deg": [-9.0, 140.0, 0.0]},
        "DirectionalLight": {"color": [1.0, 0.7, 0.45], "intensity_lux": 45000.0, "cast_shadows": True,
                             "shadow_max_distance": 70.0}}})
    ents.append({"id": "sky", "components": {
        "SkyAtmosphere": {"dynamic_sky": True, "sun_intensity": 22.0, "cloud_enabled": True, "cloud_coverage": 0.45,
                          "cloud_type": 0.3, "cloud_density": 0.7, "cloud_base_m": 1600.0, "cloud_thickness_m": 1600.0,
                          "cloud_wind": [4.0, 1.0]},
        "PostProcessVolume": {"bloom_intensity": 0.12, "bloom_threshold": 0.9, "taa_enabled": True,
                              "volumetric_fog_enabled": True, "fog_density": 0.0012, "fog_anisotropy": 0.7,
                              "fog_max_distance": 2000.0, "fog_height_falloff": 0.02, "fog_base_height": 0.0,
                              "aerial_perspective_strength": 2.4, "gtao_radius": 1.5, "gtao_intensity": 1.0,
                              "tonemap_look": 1, "tonemap_contrast": 1.05, "tonemap_saturation": 1.0,
                              "exposure_ev": 1.3, "auto_exposure_enabled": False, "white_balance": [1.04, 1.0, 0.92],
                              "vignette_intensity": 0.22, "contact_shadows_enabled": True, "micro_shadow_intensity": 0.6},
        "WindSettings": {"direction": [0.8, 0.6], "strength": 0.4, "gust_strength": 0.3}}})
    dl = "_dl/{0}/{0}_{1}_2k.{2}"
    layers = []
    for name, tile in (("mud_forest", 2.35), ("gravel", 2.0), ("mossy_rock", 6.0), ("forrest_ground_01", 2.0)):
        layers.append({"albedo": dl.format(name, "diff", "jpg"), "normal": dl.format(name, "nor_gl", "jpg"),
                       "orm": dl.format(name, "arm", "jpg"), "height": dl.format(name, "disp", "png"), "tiling_m": tile})
    trunk = {"trunk_sway": 0.3, "branch_flutter": 0.5}
    tree_lod = {"lod1_distance_m": 11.0, "impostor_distance_m": 36.0, "cull_distance_m": 1800.0, "fade_width_m": 6.0,
                "part_materials": [{"part": "twig", "material": tw}]}
    species = []
    for k, (name, dens) in enumerate((("fir_c", 0.006), ("fir_b", 0.005), ("fir_a", 0.004))):
        sp = {"mesh": f"meshes/{name}.glb", "lod1_mesh": f"meshes/{name}_lod1.glb", "density_per_m2": dens,
              "splat_layer": 0, "min_splat_weight": 0.5, "min_scale": 0.9, "max_scale": 2.4, "min_normal_y": 0.6,
              **tree_lod, **trunk}
        sp["placements"] = [{"position": [x - ORIGIN[0], 0.0, z - ORIGIN[1]], "yaw_deg": float((i * 47) % 360),
                             "scale": 1.0 + 1.3 * sc} for i, (x, z, sc) in enumerate(trees) if i % 3 == k]
        species.append(sp)
    # understory: young firs (low canopies) fill the gaps between the bare lower trunks
    species.append({"mesh": "meshes/fir_young.glb", "density_per_m2": 0.006, "splat_layer": 0, "min_splat_weight": 0.5,
                    "min_scale": 0.45, "max_scale": 0.9, "min_normal_y": 0.6, "lod1_distance_m": 200.0,
                    "impostor_distance_m": 35.0, "cull_distance_m": 400.0, "fade_width_m": 6.0,
                    "part_materials": [{"part": "twig", "material": tw}], **trunk})
    for i in range(4):
        species.append({"mesh": f"meshes/fern_{i}.glb", "density_per_m2": 0.17 if i < 2 else 0.08, "splat_layer": 1,
                        "min_splat_weight": 0.35, "min_scale": 2.0, "max_scale": 3.4, "min_normal_y": 0.65,
                        "impostor_distance_m": 0.0, "cull_distance_m": 38.0, "fade_width_m": 8.0, "cast_shadows": False,
                        "part_materials": [{"part": "fern_02", "material": leaf}]})
    species.append({"mesh": "meshes/shrub.glb", "density_per_m2": 0.08, "splat_layer": 1, "min_splat_weight": 0.4,
                    "min_scale": 3.0, "max_scale": 5.5, "min_normal_y": 0.65, "impostor_distance_m": 0.0,
                    "cull_distance_m": 50.0, "fade_width_m": 8.0, "cast_shadows": False,
                    "part_materials": [{"part": "shrub_04", "material": leaf}]})
    ents.append({"id": "terrain", "components": {
        "Transform": {"position": [ORIGIN[0], 0.0, ORIGIN[1]]},
        "Terrain": {"heightmap": "terrain/height.r16", "heightmap_width": A.HM_N, "heightmap_height": A.HM_N,
                    "sample_spacing_m": A.SPACING, "height_scale": A.H_SCALE, "height_offset": A.H_OFFSET,
                    "splatmaps": ["terrain/splat.png"], "layers": layers, "cliff_layer": 0,
                    "cliff_slope_threshold": 0.7, "macro_albedo": "terrain/macro.png", "macro_tint_strength": 0.5,
                    "anti_tiling": True, "compress_layers": True, "steep_detail_tiling_m": 48.0,
                    "detail_fade_start_m": 60.0, "detail_fade_end_m": 200.0},
        "FoliageField": {"seed": 7, "max_instances": 800000, "placement_masks": ["terrain/foliage_mask.png"],
                         "species": species}}})
    ents.append({"id": "lake", "components": {
        "Transform": {"position": [LAKE[0], 0.0, LAKE[1]]},
        "WaterSurface": {"sea_level_y": A.WATER_Y, "wave_height_m": 0.04, "wave_length_m": 5.0, "wind_speed_mps": 1.5,
                         "choppiness": 0.15, "absorption_rgb": [0.35, 0.12, 0.08], "scatter_color": [0.03, 0.10, 0.08],
                         "scatter_strength": 0.6, "shore_foam_intensity": 0.03, "crest_foam_intensity": 0.0,
                         "reflection_mode": "ssr",
                         "bounds_xz": [LAKE[0] - LAKE[2] - 15, LAKE[1] - LAKE[3] - 15, LAKE[0] + LAKE[2] + 15, LAKE[1] + LAKE[3] + 15],
                         "edge_softness_m": 2.0, "caustics_intensity": 0.3}}})
    ents.append({"id": "cabin", "components": {
        "Transform": {"position": [CABIN[0], gy, CABIN[1]], "rotation_euler_deg": [0.0, CABIN_YAW, 0.0]},
        "MeshRenderer": {"mesh": "meshes/cabin.glb"},
        "Collider": {"shape": "mesh"}, "RigidBody": {"motion_type": "static"}}})
    cx, cy, cz = A.rot_y(CHIMNEY_TOP, CABIN_YAW)
    ents.append({"id": "chimney_smoke", "components": {
        "Transform": {"position": [CABIN[0] + cx, gy + cy, CABIN[1] + cz]},
        "VfxEffect": {"recipe": "vfx/chimney_smoke.yun.vfx.json", "tier": "medium"}}})
    # props: mossy rocks along the path and shore, a stump near the porch
    props = [("rock_0", (-10.5, 3.5), 0.6, 20), ("rock_3", (-14.0, -14.0), 0.8, 110), ("rock_4", (-20.0, -20.5), 1.0, 200),
             ("rock_1", (-3.0, -9.0), 0.5, 60), ("rock_5", (-26.0, -24.0), 1.2, 300), ("stump", (-4.5, 2.0), 1.4, 30),
             ("rock_2", (11.5, 3.0), 0.7, 150)]
    for name, (x, z), s, yaw in props:
        ents.append({"id": f"prop_{name}_{int(x)}", "components": {
            "Transform": {"position": [x, height_at(x, z) - 0.15 * s, z], "rotation_euler_deg": [0.0, float(yaw), 0.0],
                          "scale": [s, s, s]},
            "MeshRenderer": {"mesh": f"meshes/{name}.glb"}}})
    for i, (x, z, sc) in enumerate(trees):
        ents.append({"id": f"tree_col_{i:02d}", "components": {
            "Transform": {"position": [x, height_at(x, z) + 3.0, z]},
            "Collider": {"shape": "capsule", "radius": 0.35 * (1.0 + 1.3 * sc) / 1.6, "height": 6.0},
            "RigidBody": {"motion_type": "static"}}})
    scene = {"version": "1.0", "settings": {"fixed_dt": 0.016666668, "seed": 42, "gravity": [0.0, -9.81, 0.0]},
             "entities": ents}
    with open(os.path.join(ROOT, "forest_cabin_c.yun.scene.json"), "w", encoding="utf-8", newline="\n") as fh:
        json.dump(scene, fh, indent=1)
    shutil.copy(os.path.join(ROOT, "meshes", "fir_c_lod1.glb"), os.path.join(ROOT, "meshes", "fir_young.glb"))
    shutil.copy(os.path.join(SCENE_A, "scripts", "fp_walker.ts"), os.path.join(ROOT, "scripts", "fp_walker.ts"))
    shutil.copy(os.path.join(SCENE_A, "vfx", "chimney_smoke.yun.vfx.json"), os.path.join(ROOT, "vfx", "chimney_smoke.yun.vfx.json"))
    return len(trees)


if __name__ == "__main__":
    h = A.build_terrain()
    foliage_mask()
    n = build(h)
    print(json.dumps({"hero_trees": n, "cabin_ground_y": float(h(*CABIN))}))
