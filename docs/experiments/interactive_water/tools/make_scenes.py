"""상호작용 파문 시험 장면 두 개를 만든다(외부 에셋 없음, 결정적).

  python -P docs/experiments/interactive_water/tools/make_scenes.py

scenes/pond.yun.scene.json    얕은 연못: 공이 떨어지고 안드로이드가 물을 헤치고 걷는다
scenes/flooded.yun.scene.json 침수 기관실(phase_f2b sub_engine_room): 무릎 높이 물, 단단한 벽
두 장면 모두 파문이 켜져 있다. 끈 장면은 capture.py가 ripple_strength 0으로 만든다.
*_splash 장면은 여기에 물 튐과 물 경계선(메니스커스)을 켜고, 가까운 카메라와 돌·말뚝을 더한 것이다.
끈 장면은 splash_strength와 meniscus_strength를 0으로 만들며 파문은 그대로 둔다.
"""
import copy
import json
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
REPO = ROOT.parents[2]
SCENES = ROOT / "scenes"
CHARACTER = "../../../../samples/skyline42/characters/skyline_android.character.json"
N, SPACING, SCALE, OFFSET = 129, 0.25, 4.0, -2.0


def pond_textures():
    (SCENES / "terrain").mkdir(parents=True, exist_ok=True)
    axis = (np.arange(N) - (N - 1) / 2) * SPACING
    x, z = np.meshgrid(axis, axis)
    r = np.hypot(x / 1.25, z) * (1 + 0.07 * np.sin(3 * np.arctan2(z, x) + 0.6))
    t = np.clip((r - 1.5) / 5.0, 0, 1)
    h = -0.85 + 1.25 * t * t * (3 - 2 * t) + 0.02 * np.sin(2.3 * x + 0.4) * np.sin(1.9 * z)
    h16 = np.round((h - OFFSET) / SCALE * 65535).astype("<u2")
    (SCENES / "terrain/pond.r16").write_bytes(h16.tobytes())
    Image.new("RGBA", (4, 4), (255, 0, 0, 0)).save(SCENES / "terrain/splat.png")
    # Tiling pebbles: distance to jittered cell points, one tone per pebble.
    rng = np.random.default_rng(3)
    size, cells = 512, 16
    pts = rng.random((cells, cells, 2)) * 0.8 + 0.1
    tone = rng.random((cells, cells, 1)) * 0.10 + 0.88
    tint = np.array([[[0.80, 0.74, 0.62]]]) + (rng.random((cells, cells, 3)) - 0.5) * 0.03
    v, u = np.mgrid[0:size, 0:size] / size * cells
    iu, iv = u.astype(int), v.astype(int)
    f1, f2 = np.full(u.shape, 9.0), np.full(u.shape, 9.0)
    color = np.zeros(u.shape + (3,))
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            cx, cy = (iu + dx) % cells, (iv + dy) % cells
            d = np.hypot(iu + dx + pts[cy, cx, 0] - u, iv + dy + pts[cy, cx, 1] - v)
            near = d < f1
            f2 = np.where(near, f1, np.minimum(f2, d))
            color[near] = (tone * tint)[cy, cx][near]
            f1 = np.where(near, d, f1)
    shade = np.clip((f2 - f1) * 3.0, 0, 1)[..., None] * 0.12 + 0.88
    Image.fromarray((np.clip(color * shade, 0, 1) * 255).astype("uint8")).save(SCENES / "terrain/pebbles.png")


def entity(eid, **components):
    return {"id": eid, "components": components}


def pose(position, rotation=(0, 0, 0), scale=(1, 1, 1)):
    return {"position": list(position), "rotation_euler_deg": list(rotation), "scale": list(scale)}


RIPPLES = {"ripple_strength": 1.0, "ripple_decay_s": 2.5, "ripple_caustics": 1.0}
SPLASH = {"splash_strength": 1.0, "meniscus_strength": 1.0}


def pond():
    pond_textures()
    half = (N - 1) / 2 * SPACING
    water = {"sea_level_y": 0.0, "wave_height_m": 0.012, "wave_length_m": 2.2, "wind_speed_mps": 1.0, "choppiness": 0.1,
             "absorption_rgb": [0.40, 0.11, 0.09], "scatter_color": [0.02, 0.07, 0.06], "scatter_strength": 0.35,
             "edge_fade_m": 0.05, "shore_foam_intensity": 0.0, "crest_foam_intensity": 0.0, "clipmap_levels": 9,
             "clipmap_cell_m": 0.0625, "caustics_intensity": 0.5, "caustics_scale_m": 1.2, "wet_runup_m": 0.02, "wet_band_m": 0.08,
             "ripple_caustics_depth_m": 0.7, **RIPPLES}
    return {
        "version": "1.0",
        "settings": {"fixed_dt": 1 / 60, "seed": 7, "gravity": [0, -9.81, 0]},
        "entities": [
            entity("cam", Transform=pose((0.6, 2.1, 6.2), (-20, 4, 0)), Camera={"fov_deg": 55, "near_plane": 0.05, "far_plane": 400, "primary": True}),
            entity("top", Transform=pose((0.2, 5.5, 2.4), (-68, 0, 0)), Camera={"fov_deg": 55, "near_plane": 0.05, "far_plane": 400, "primary": False}),
            entity("sun", Transform=pose((0, 0, 0), (-52, 150, 0)),
                   DirectionalLight={"color": [1, 0.95, 0.86], "intensity_lux": 60000, "cast_shadows": True, "shadow_max_distance": 40}),
            entity("sky", SkyAtmosphere={"dynamic_sky": True, "sun_intensity": 20},
                   PostProcessVolume={"taa_enabled": True, "bloom_intensity": 0.05, "auto_exposure_enabled": False, "exposure_ev": 0.0, "tonemap_look": 1}),
            entity("ground", Transform=pose((-half, 0, -half)),
                   Terrain={"heightmap": "terrain/pond.r16", "heightmap_width": N, "heightmap_height": N, "sample_spacing_m": SPACING,
                            "height_scale": SCALE, "height_offset": OFFSET, "clipmap_cell_m": 0.125, "splatmaps": ["terrain/splat.png"],
                            "layers": [{"albedo": "terrain/pebbles.png", "tiling_m": 1.6}]}),
            entity("pond", Transform=pose((0, 0, 0)), WaterSurface=water),
            entity("ball", Transform=pose((-0.9, 2.2, 1.9), scale=(0.36, 0.36, 0.36)),
                   MeshRenderer={"mesh": "procedural://sphere", "material": "materials/ball.yun.mat.json"},
                   Collider={"shape": "sphere", "radius": 0.18}, RigidBody={"motion_type": "dynamic", "mass": 6.0}),
            entity("android", Transform=pose((4.6, 0, -0.6), (0, -90, 0)),
                   SkinnedCharacter={"character": CHARACTER, "path": [[-4.6, 0, 0.0]], "loop": False, "speed_mps": 1.2, "lod": "full",
                                     "base_color": [0.62, 0.64, 0.68, 1], "roughness": 0.36, "metallic": 0.4}),
        ],
    }


def splash_variant(scene, extra):
    """The same scene with splashes and meniscus on, plus cameras and solids that show them."""
    scene = copy.deepcopy(scene)
    for e in scene["entities"]:
        w = e["components"].get("WaterSurface")
        if w:
            w.update(SPLASH if w.get("ripple_strength", 0) > 0 else {"meniscus_strength": 1.0})
    scene["entities"] += extra
    return scene


def camera(eid, position, rotation, fov):
    return entity(eid, Transform=pose(position, rotation), Camera={"fov_deg": fov, "near_plane": 0.05, "far_plane": 400, "primary": False})


def solid(eid, mesh, position, scale, material):
    return entity(eid, Transform=pose(position, scale=scale), MeshRenderer={"mesh": f"procedural://{mesh}", "material": material})


def pond_splash():
    return splash_variant(pond(), [
        camera("impact", (-0.5, 0.75, 4.0), (-10, 11, 0), 40),
        camera("wade", (2.4, 0.8, 1.9), (-14, 0, 0), 40),
        camera("line", (1.35, 0.75, 3.1), (-28, 0, 0), 34),
        camera("stand", (1.35, 1.6, 5.0), (-25, 0, 0), 45),  # eye height, 3.6 m from the solids
        solid("stone", "sphere", (1.15, -0.02, 1.9), (0.5, 0.36, 0.42), "materials/stone.yun.mat.json"),
        solid("post", "cube", (1.65, 0.0, 1.75), (0.13, 1.5, 0.13), "materials/stone.yun.mat.json"),
    ])


def flooded_splash():
    return splash_variant(flooded(), [camera("impact", (2.4, 1.05, -12.3), (-14, 25, 0), 45)])


def flooded():
    src = REPO / "docs/experiments/phase_f2b/slices/sub_engine_room/flooding_engine_room.yun.scene.json"
    # The room is open at the top so the work light reaches the bed (MeshRenderer.cast_shadows is not read by the runtime).
    scene = json.loads(src.read_text(encoding="utf-8"))
    kept = []
    for e in copy.deepcopy(scene["entities"]):
        c = e["components"]
        if e["id"] in ("Player", "View0", "View2") or e["id"].startswith(("Z2", "C1", "Z1Ceiling")):
            continue
        mesh = c.get("MeshRenderer")
        if mesh and mesh.get("material"):
            mesh["material"] = "../../phase_f2b/slices/sub_engine_room/" + mesh["material"]
        if e["id"] == "Z1FloorMesh":
            mesh["material"] = "materials/pale_floor.yun.mat.json"  # so the light on the bed shows
        kept.append(e)
    water = {"sea_level_y": 0.42, "wave_height_m": 0.006, "wave_length_m": 1.6, "wind_speed_mps": 0.6, "choppiness": 0.05,
             "absorption_rgb": [0.7, 0.25, 0.22], "scatter_color": [0.015, 0.06, 0.055], "scatter_strength": 0.4, "edge_fade_m": 0.01,
             "shore_foam_intensity": 0.0, "crest_foam_intensity": 0.0, "clipmap_levels": 7, "clipmap_cell_m": 0.0625,
             "caustics_intensity": 0.4, "caustics_scale_m": 1.0, "wet_runup_m": 0.0, "wet_band_m": 0.05, "edge_softness_m": 0.0}
    room = {**water, "bounds_xz": [-3.5, -18.2, 3.5, -11.0], "ripple_area_m": 12.0, "ripple_caustics_depth_m": 0.42, **RIPPLES}
    hall = {**water, "bounds_xz": [-1.2, -11.0, 1.2, -7.1]}
    scene["entities"] = [
        entity("cam", Transform=pose((2.6, 1.9, -11.6), (-27, 26, 0)), Camera={"fov_deg": 62, "near_plane": 0.05, "far_plane": 100, "primary": True}),
        entity("top", Transform=pose((0.6, 3.0, -12.9), (-66, 0, 0)), Camera={"fov_deg": 75, "near_plane": 0.05, "far_plane": 100, "primary": False}),
        *kept,
        entity("worklight", Transform=pose((0, 0, 0), (-62, 35, 0)),
               DirectionalLight={"color": [0.75, 0.9, 1.0], "intensity_lux": 30000, "cast_shadows": True, "shadow_max_distance": 25}),
        entity("flood", Transform=pose((0, 0, 0)), WaterSurface=room),
        entity("flood_hall", Transform=pose((0, 0, 0)), WaterSurface=hall),
        entity("crate", Transform=pose((1.5, 2.4, -14.2), (12, 25, 8), (0.5, 0.36, 0.36)),
               MeshRenderer={"mesh": "procedural://cube", "material": "../../phase_f2b/slices/sub_engine_room/materials/accent.yun.mat.json"},
               Collider={"shape": "box", "half_extents": [0.25, 0.18, 0.18]}, RigidBody={"motion_type": "dynamic", "mass": 20.0}),
        entity("android", Transform=pose((0.3, 0, -17.4), (0, 0, 0)),
               SkinnedCharacter={"character": CHARACTER, "path": [[0.3, 0, -13.4], [-2.2, 0, -12.6], [-2.4, 0, -16.6]], "loop": False,
                                 "speed_mps": 1.1, "lod": "full", "base_color": [0.5, 0.54, 0.58, 1], "roughness": 0.4, "metallic": 0.4}),
    ]
    return scene


def main():
    (SCENES / "materials").mkdir(parents=True, exist_ok=True)
    (SCENES / "materials/ball.yun.mat.json").write_text(json.dumps(
        {"version": "1.0", "shader": "pbr_deferred", "scalars": {"metallic": 0.0, "roughness": 0.35},
         "vectors": {"base_color": [0.75, 0.12, 0.05, 1]}}, indent=1), encoding="utf-8")
    (SCENES / "materials/pale_floor.yun.mat.json").write_text(json.dumps(
        {"version": "1.0", "shader": "pbr_deferred", "scalars": {"metallic": 0.0, "roughness": 0.7},
         "vectors": {"base_color": [0.55, 0.55, 0.52, 1]}}, indent=1), encoding="utf-8")
    (SCENES / "materials/stone.yun.mat.json").write_text(json.dumps(
        {"version": "1.0", "shader": "pbr_deferred", "scalars": {"metallic": 0.0, "roughness": 0.75},
         "vectors": {"base_color": [0.42, 0.40, 0.36, 1]}}, indent=1), encoding="utf-8")
    for name, scene in (("pond", pond()), ("flooded", flooded()), ("pond_splash", pond_splash()), ("flooded_splash", flooded_splash())):
        (SCENES / f"{name}.yun.scene.json").write_text(json.dumps(scene, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
