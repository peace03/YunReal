# 2026 lighting lab scene (item 174): a closed room with a window and a door (light-leak test for
# the probe GI) inside a courtyard of lamp posts, torches and crates (many-light test for ReSTIR DI).
# Primitive cubes only, so the scene needs no downloaded asset.
#   python -P make_lab_scene.py            -> ../scenes/lighting_lab.yun.scene.json (+ materials)
# Variants are scene.patch steps (see ../steps): day (sun through the window) / night (124 lights).
import json
import math
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "scenes")

MATERIALS = {
    "ground": ([0.32, 0.30, 0.27], 0.9, 0.0),
    "wall_white": ([0.72, 0.70, 0.66], 0.85, 0.0),
    "wall_red": ([0.62, 0.08, 0.06], 0.8, 0.0),
    "floor_wood": ([0.42, 0.28, 0.17], 0.7, 0.0),
    "roof": ([0.25, 0.22, 0.20], 0.9, 0.0),
    "crate": ([0.45, 0.33, 0.20], 0.75, 0.0),
    "stone": ([0.50, 0.49, 0.46], 0.8, 0.0),
    "pole": ([0.08, 0.08, 0.09], 0.4, 0.9),
    "brass": ([0.85, 0.65, 0.35], 0.3, 1.0),
}


def mat_file(name):
    return f"materials/{name}.yun.mat.json"


def write_materials():
    os.makedirs(os.path.join(OUT, "materials"), exist_ok=True)
    for name, (color, rough, metal) in MATERIALS.items():
        doc = {"$schema": "../../../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_forward",
               "alpha_mode": "opaque", "double_sided": False,
               "scalars": {"metallic": metal, "roughness": rough}, "vectors": {"base_color": color + [1.0]}}
        with open(os.path.join(OUT, mat_file(name)), "w", encoding="utf-8", newline="\n") as f:
            json.dump(doc, f, indent=2)
            f.write("\n")


entities = []


def ent(eid, comps):
    entities.append({"id": eid, "name": eid, "components": comps})


def box(eid, center, size, mat, shadows=True):
    ent(eid, {"Transform": {"position": center, "rotation_euler_deg": [0.0, 0.0, 0.0], "scale": size},
              "MeshRenderer": {"mesh": "procedural://cube", "material": mat_file(mat), "cast_shadows": shadows,
                               "visible": True}})


def light(eid, pos, color, lumens, radius, source=0.0, flicker=0.0):
    ent(eid, {"Transform": {"position": pos, "rotation_euler_deg": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
              "PointLight": {"color": color, "intensity_lumens": lumens, "radius": radius,
                             "source_radius": source, "flicker": flicker}})


def build():
    ent("main_camera", {"Transform": {"position": [0.3, 1.5, 2.3], "rotation_euler_deg": [-8.0, 8.0, 0.0],
                                      "scale": [1.0, 1.0, 1.0]},
                        "Camera": {"fov_deg": 78.0, "near_plane": 0.05, "far_plane": 600.0, "primary": True}})
    ent("street_cam", {"Transform": {"position": [14.0, 7.5, 22.0], "rotation_euler_deg": [-17.0, 28.0, 0.0],
                                     "scale": [1.0, 1.0, 1.0]},
                       "Camera": {"fov_deg": 60.0, "near_plane": 0.1, "far_plane": 600.0, "primary": False}})
    ent("outside_cam", {"Transform": {"position": [-9.0, 2.2, 6.0], "rotation_euler_deg": [-6.0, -55.0, 0.0],
                                      "scale": [1.0, 1.0, 1.0]},
                        "Camera": {"fov_deg": 60.0, "near_plane": 0.1, "far_plane": 600.0, "primary": False}})
    # Sun from -X (through the window), 32 deg high.
    ent("sun", {"Transform": {"position": [0.0, 20.0, 0.0], "rotation_euler_deg": [-32.0, -100.0, 0.0],
                              "scale": [1.0, 1.0, 1.0]},
                "DirectionalLight": {"color": [1.0, 0.93, 0.82], "intensity_lux": 90000.0, "cast_shadows": True}})
    ent("sky", {"SkyAtmosphere": {"sky_intensity": 1.0, "ibl_intensity": 1.0}})
    ent("post", {"PostProcessVolume": {"exposure_ev": 0.0, "volumetric_fog_enabled": False, "bloom_intensity": 0.05,
                                       "probe_gi_enabled": False, "probe_gi_spacing_m": 1.0,
                                       "many_lights_enabled": False}})
    box("ground", [0.0, -0.1, 0.0], [90.0, 0.2, 90.0], "ground")
    # Room: interior x [-3, 3], y [0, 3], z [-2.5, 2.5]; walls 0.2 thick.
    box("floor_in", [0.0, 0.01, 0.0], [6.0, 0.02, 5.0], "floor_wood", shadows=False)
    box("wall_back", [0.0, 1.6, -2.6], [6.4, 3.2, 0.2], "wall_white")
    box("wall_right", [3.1, 1.6, 0.0], [0.2, 3.2, 5.0], "wall_red")
    # Left wall with a window z [-1, 1], y [1, 2.2].
    box("wall_left_a", [-3.1, 1.6, -1.8], [0.2, 3.2, 1.6], "wall_white")
    box("wall_left_b", [-3.1, 1.6, 1.8], [0.2, 3.2, 1.6], "wall_white")
    box("wall_left_sill", [-3.1, 0.5, 0.0], [0.2, 1.0, 2.0], "wall_white")
    box("wall_left_head", [-3.1, 2.7, 0.0], [0.2, 1.0, 2.0], "wall_white")
    # Front wall with a door x [-0.5, 0.5], y [0, 2.2].
    box("wall_front_a", [-1.85, 1.6, 2.6], [2.7, 3.2, 0.2], "wall_white")
    box("wall_front_b", [1.85, 1.6, 2.6], [2.7, 3.2, 0.2], "wall_white")
    box("wall_front_head", [0.0, 2.7, 2.6], [1.0, 1.0, 0.2], "wall_white")
    box("roof", [0.0, 3.3, 0.0], [6.8, 0.2, 5.8], "roof")
    box("table", [0.8, 0.4, -0.8], [1.6, 0.8, 0.9], "crate")
    box("shelf", [2.6, 1.0, -1.6], [0.6, 2.0, 1.4], "crate")
    box("brass_box", [0.6, 1.0, -0.7], [0.3, 0.4, 0.3], "brass")
    # Courtyard: crates and stone pillars.
    k = 0
    for i in range(-4, 5):
        for j in range(-4, 5):
            x, z = i * 7.0 + 3.5, j * 7.0 + 3.5
            if abs(x) < 6 and abs(z) < 6:
                continue
            k += 1
            if (i + j) % 2 == 0:
                box(f"pillar_{k}", [x, 1.5, z], [0.6, 3.0, 0.6], "stone")
            else:
                box(f"crate_{k}", [x, 0.5, z], [1.0, 1.0, 1.0], "crate")
    # Lamp posts on a 6 m grid (warm 2700 K sodium-ish), 100 lights.
    n = 0
    for i in range(-5, 5):
        for j in range(-5, 5):
            x, z = i * 6.0 + 3.0, j * 6.0 + 3.0
            if abs(x) < 6 and abs(z) < 6:
                continue
            n += 1
            box(f"post_{n}", [x, 1.6, z], [0.12, 3.2, 0.12], "pole")
            light(f"lamp_{n}", [x, 3.35, z], [1.0, 0.72, 0.42], 1600.0, 10.0, source=0.12)
    # Torches on the room's outer walls (flicker) and braziers.
    torches = [[-3.45, 1.9, -2.3], [-3.45, 1.9, 2.3], [3.45, 1.9, -2.0], [3.45, 1.9, 2.0], [-2.0, 1.9, 2.95],
               [2.0, 1.9, 2.95], [-2.0, 1.9, -2.95], [2.0, 1.9, -2.95]]
    for t, p in enumerate(torches):
        light(f"torch_{t}", p, [1.0, 0.55, 0.22], 900.0, 7.0, source=0.06, flicker=0.35)
    for b in range(12):
        a = b / 12.0 * 2.0 * math.pi
        light(f"brazier_{b}", [math.cos(a) * 17.0, 0.9, math.sin(a) * 17.0], [1.0, 0.45, 0.15], 1400.0, 8.0,
              source=0.2, flicker=0.5)
    # Room interior: candles.
    for c, p in enumerate([[0.4, 0.95, -0.6], [1.3, 0.95, -1.0], [2.5, 2.15, -1.3], [-2.4, 0.4, -2.2]]):
        light(f"candle_{c}", p, [1.0, 0.6, 0.3], 120.0, 4.0, source=0.02, flicker=0.2)
    return n + len(torches) + 12 + 4


def main():
    write_materials()
    lights = build()
    doc = {"$schema": "../../../../schemas/yun.scene.schema.json", "version": "1.0",
           "settings": {"fixed_dt": 1.0 / 60.0, "seed": 42, "gravity": [0.0, -9.81, 0.0]},
           "entities": entities}
    path = os.path.join(OUT, "lighting_lab.yun.scene.json")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=1)
        f.write("\n")
    print(f"{path}: {len(entities)} entities, {lights} point lights")


if __name__ == "__main__":
    main()
