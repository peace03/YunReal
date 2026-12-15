"""Writes the ③ A/B scenes (200 distant scanned rocks on the path D terrain, lake removed).

far_props_mesh.yun.scene.json      200 MeshRenderer entities (engine mesh LOD), grounded by the
                                   steps file far_props_ground.json (scene.place_grounded).
far_props_impostor.yun.scene.json  the same 200 as FoliageSpecies.placements past
                                   impostor_distance_m: the engine's 8x8 octahedral impostors.
Run it twice: without arguments (both scenes, then far_props_ground.json grounds and saves the
mesh scene), then with --from-grounded (the impostor scene takes the grounded transforms, so both
variants put every rock at the same place).
Only scene text is written; every asset comes from tools/prepare_path_d.ps1.
"""
import json
import math
import random
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
SCENES = HERE.parent / "scenes"
D = "../../prompt_to_scene/scene_d/"
SRC = HERE.parent.parent / "prompt_to_scene" / "scene_d" / "forest_cabin_d5.yun.scene.json"
ROCK = D + "assets/rock2_07/rock2_07.processed.glb"
TERRAIN_ORIGIN = (-2048.0, -2048.0)
COUNT = 200
CAM = [0.0, 30.0, 0.0]


def rebase(obj):
    """Scene-relative asset paths of the path D terrain, seen from scenes/."""
    if isinstance(obj, dict):
        return {k: rebase(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [rebase(v) for v in obj]
    if isinstance(obj, str) and obj and "/" in obj:
        return D + obj
    return obj


def main() -> int:
    src = json.loads(SRC.read_text(encoding="utf-8"))
    by_id = {e["id"]: e for e in src["entities"]}
    rng = random.Random(7)
    rocks = []
    for _ in range(COUNT):
        dist = rng.uniform(100.0, 450.0)
        ang = math.radians(rng.uniform(-24.0, 24.0))
        x = CAM[0] + dist * math.cos(ang)
        z = CAM[2] + dist * math.sin(ang)
        rocks.append((round(x, 2), round(z, 2), round(rng.uniform(0.0, 360.0), 1), round(rng.uniform(6.0, 10.0), 2)))

    terrain = by_id["terrain"]
    base = [
        {"id": "cam", "name": "cam", "components": {
            "Transform": {"position": CAM, "rotation_euler_deg": [-4.0, -90.0, 0.0]},
            "Camera": {"fov_deg": 62.0, "near_plane": 0.1, "far_plane": 4000.0, "primary": True}}},
        by_id["sun"],
        by_id["sky"],
    ]
    terrain_mesh = {"id": "terrain", "name": "terrain", "components": {
        "Transform": terrain["components"]["Transform"], "Terrain": rebase(terrain["components"]["Terrain"])}}

    mesh_entities = [dict(e) for e in base] + [terrain_mesh]
    steps = []
    for i, (x, z, yaw, s) in enumerate(rocks):
        rid = f"rock_{i:03d}"
        mesh_entities.append({"id": rid, "name": rid, "components": {
            "Transform": {"position": [x, 0.0, z], "rotation_euler_deg": [0.0, yaw, 0.0], "scale": [s, s, s]},
            "MeshRenderer": {"mesh": ROCK, "cast_shadows": True, "visible": True, "lod_enabled": True}}})
        steps.append({"tool": "scene.place_grounded", "args": {"entity_id": rid, "x": x, "z": z}})

    placements_on_terrain = True
    if "--from-grounded" in sys.argv:
        grounded = json.loads((SCENES / "far_props_mesh.yun.scene.json").read_text(encoding="utf-8"))
        ys = {e["id"]: e["components"]["Transform"]["position"][1] for e in grounded["entities"] if e["id"].startswith("rock_")}
        placements_on_terrain = False
        heights = [ys[f"rock_{i:03d}"] for i in range(COUNT)]
    else:
        heights = [0.0] * COUNT
    species = {"mesh": ROCK, "impostor_distance_m": 60.0, "lod1_distance_m": 30.0, "cull_distance_m": 3000.0,
               "density_per_m2": 0.0, "cast_shadows": True, "trunk_sway": 0.0, "branch_flutter": 0.0,
               "leaf_jitter": 0.0, "placements_on_terrain": placements_on_terrain,
               "placements": [{"position": [x - TERRAIN_ORIGIN[0], y, z - TERRAIN_ORIGIN[1]], "yaw_deg": yaw,
                               "scale": s} for (x, z, yaw, s), y in zip(rocks, heights)]}
    terrain_imp = json.loads(json.dumps(terrain_mesh))
    terrain_imp["components"]["FoliageField"] = {"species": [species], "seed": 1,
                                                 "area_min": [0.0, 0.0], "area_max": [4096.0, 4096.0]}
    imp_entities = [dict(e) for e in base] + [terrain_imp]

    outputs = [("far_props_impostor", imp_entities)]
    if "--from-grounded" not in sys.argv:
        outputs.append(("far_props_mesh", mesh_entities))
    for name, ents in outputs:
        doc = {"version": src.get("version", "1.0"), "entities": ents}
        (SCENES / f"{name}.yun.scene.json").write_text(json.dumps(doc, indent=1, ensure_ascii=False) + "\n",
                                                       encoding="utf-8")
    if "--from-grounded" not in sys.argv:
        scene = "docs/experiments/cheap_fake_rendering/scenes/far_props_mesh.yun.scene.json"
        steps = [{"tool": "scene.load", "args": {"scene_path": scene}}] + steps + \
                [{"tool": "scene.save", "args": {"scene_path": scene}}]
        (HERE.parent / "steps" / "far_props_ground.json").write_text(json.dumps(steps, indent=0) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
