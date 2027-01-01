"""Create a deterministic forest and compare mesh and PDO impostor rendering."""

import argparse
from copy import deepcopy
import importlib.util
import json
import math
import os
from pathlib import Path
import random
import struct
import tempfile

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[3]


def load_script(name, path):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def make_tree(folder):
    """Build an original conifer with offset evergreen boughs and a tapered trunk."""
    payload = bytearray()
    views, accessors, primitives = [], [], []

    def primitive(positions, indices, material):
        offset = len(payload)
        payload.extend(struct.pack(f"<{len(positions) * 3}f", *(v for p in positions for v in p)))
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(payload) - offset})
        pos_index = len(accessors)
        accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": len(positions), "type": "VEC3",
                          "min": [min(a) for a in zip(*positions)], "max": [max(a) for a in zip(*positions)]})
        normals = [[0.0, 0.0, 0.0] for _ in positions]
        for start in range(0, len(indices), 3):
            a, b, c = indices[start:start + 3]
            u = [positions[b][i] - positions[a][i] for i in range(3)]
            v = [positions[c][i] - positions[a][i] for i in range(3)]
            cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            for index in (a, b, c):
                for axis in range(3):
                    normals[index][axis] += cross[axis]
        offset = len(payload)
        for normal in normals:
            length = math.hypot(*normal)
            payload.extend(struct.pack("<3f", *(v / length for v in normal)))
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(payload) - offset})
        accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": len(positions), "type": "VEC3"})
        offset = len(payload)
        payload.extend(struct.pack(f"<{len(indices)}I", *indices))
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(payload) - offset})
        accessors.append({"bufferView": len(views) - 1, "componentType": 5125, "count": len(indices), "type": "SCALAR"})
        primitives.append({"attributes": {"POSITION": pos_index, "NORMAL": pos_index + 1},
                           "indices": pos_index + 2, "material": material})

    def rings(profiles, slices, irregularity):
        positions, indices = [], []
        for level, (height, radius, x, z) in enumerate(profiles):
            for i in range(slices):
                angle = math.tau * i / slices
                r = radius * (1 + irregularity * math.sin(angle * 5 + level * 0.37))
                positions.append((x + r * math.cos(angle), height, z + r * math.sin(angle)))
                if level:
                    a, b = (level - 1) * slices + i, (level - 1) * slices + (i + 1) % slices
                    indices.extend((a, a + slices, b, b, a + slices, b + slices))
        return positions, indices

    pos, idx = rings([(0, 0.27, 0, 0), (4, 0.18, 0.1, 0), (8.5, 0.04, 0.1, 0)], 18, 0.05)
    primitive(pos, idx, 0)
    for level in range(7):
        y = 1.8 + level * 0.9
        r = 2.05 - level * 0.24
        x, z = 0.18 * math.cos(level * 2.4), 0.18 * math.sin(level * 2.4)
        pos, idx = rings([(y - 0.27, r * 0.18, x, z), (y, r, x, z), (y + 0.36, r * 0.76, x, z),
                          (y + 0.85, r * 0.40, x, z), (y + 1.55, 0.02, x, z)], 32, 0.20)
        primitive(pos, idx, 1 + level % 2)
    mesh = folder / "conifer.gltf"
    (folder / "conifer.bin").write_bytes(payload)
    colors = [[0.18, 0.071, 0.027, 1], [0.037, 0.119, 0.045, 1], [0.052, 0.166, 0.057, 1]]
    mesh.write_text(json.dumps({
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": primitives}], "buffers": [{"uri": "conifer.bin", "byteLength": len(payload)}],
        "bufferViews": views, "accessors": accessors,
        "materials": [{"doubleSided": True, "pbrMetallicRoughness": {"baseColorFactor": c, "metallicFactor": 0,
                                                                 "roughnessFactor": 0.9}} for c in colors],
    }), encoding="utf-8")
    return mesh, sum(accessors[p["indices"]]["count"] // 3 for p in primitives)


def cases(folder, baker):
    mesh, triangles = make_tree(folder)
    ground = folder / "ground.r16"
    ground.write_bytes(bytes(257 * 257 * 2))
    scene = baker.bake_scene(mesh, ground)
    scene["entities"][0]["components"] = {
        "Transform": {"position": [0, 13, 6], "rotation_euler_deg": [-4, 0, 0]},
        "Camera": {"primary": True, "fov_deg": 64, "near_plane": 0.1, "far_plane": 1200},
    }
    scene["entities"].extend([
        baker.entity("sun", Transform={"rotation_euler_deg": [-27, 43, 0]},
                     DirectionalLight={"intensity_lux": 49000, "cast_shadows": True}),
        baker.entity("sky", SkyAtmosphere={}, PostProcessVolume={"taa_enabled": True}),
    ])
    ground_components = scene["entities"][1]["components"]
    ground_components["Transform"]["position"] = [-330, 0, -620]
    ground_components["Terrain"].update(heightmap_width=257, heightmap_height=257, sample_spacing_m=3,
                                        generate_collider=False)
    field = ground_components["FoliageField"]
    field.update(area_max=[768, 768])
    rng = random.Random(7639)
    field["species"][0].update(
        lod1_distance_m=30, impostor_distance_m=60, fade_width_m=10,
        trunk_sway=0, branch_flutter=0, leaf_jitter=0,
        placements=[
            {"position": [330 + rng.uniform(-1.0, 1.0) * dist * 0.6, 0, 620 - dist],
             "scale": rng.uniform(0.65, 1.35), "yaw_deg": rng.uniform(0, 360)}
            for dist in (rng.uniform(64, 540) for _ in range(2500))
        ],
    )
    original = deepcopy(scene)
    original["entities"][1]["components"]["FoliageField"]["species"][0]["impostor_distance_m"] = 0
    result = {}
    for name, value in [("mesh", original), ("impostor", scene)]:
        path = folder / (name + ".yun.scene.json")
        path.write_text(json.dumps(value), encoding="utf-8")
        result[name] = path
    return result, triangles


def measure(exe, scenes, triangles, out, player_class, frames, warmup, validation):
    results = {}
    os.environ.pop("YR_IMPOSTOR_BAKE_DIR", None)
    os.environ.pop("YR_IMPOSTOR_GRID", None)
    for name, scene in scenes.items():
        os.environ["YR_IMPOSTOR_PDO"] = str(int(name == "impostor"))
        run = out / name
        run.mkdir(exist_ok=True)
        player = player_class(str(exe), str(ROOT), str(scene), 1920, 1080, validation, run / "player.log")
        try:
            player.call("scene.prewarm", {"frames": 2})
            profile = json.loads(player.call("render.profile_frame", {"frames": frames, "warmup_frames": warmup}))
            player.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": ["lit"],
                                              "output_dir": str(run), "frames": 32, "camera_entity": "camera"})
        finally:
            player.close()
        foliage = profile["foliage"]
        if not foliage["valid"] or not foliage["visible_instances"] or (name == "impostor") != bool(foliage["impostor_instances"]):
            raise ValueError(f"Unexpected foliage counters for {name}: {foliage}")
        profile["foliage_gbuffer_triangles"] = (
            triangles * (foliage["lod0_instances"] + foliage["lod1_instances"]) + 2 * foliage["impostor_instances"]
        )
        results[name] = profile
    return results


def sheet(out):
    canvas = Image.new("RGB", (1920, 928), "#20272d")
    draw = ImageDraw.Draw(canvas)
    font_path = Path(os.environ.get("WINDIR", "")) / "Fonts/malgun.ttf"
    font = ImageFont.truetype(str(font_path), 21) if font_path.is_file() else None
    labels = ("원본 3D 메시", "팔면체 임포스터 + PDO") if font else ("3D Mesh", "Octahedral Impostor + PDO")
    for i, (name, label) in enumerate(zip(("mesh", "impostor"), labels)):
        with Image.open(out / name / "lit.png") as png:
            rgb = png.convert("RGB")
            canvas.paste(rgb.resize((960, 540), Image.Resampling.LANCZOS), (i * 960, 36))
            detail = rgb.crop((710, 478, 1210, 658)).resize((960, 346), Image.Resampling.LANCZOS)
            canvas.paste(detail, (i * 960, 582))
        draw.text((i * 960 + 16, 5), label, fill="white", font=font)
    canvas.save(out / "forest_comparison.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--warmup", type=int, default=600)
    parser.add_argument("--validation", action="store_true")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    baker = load_script("impostor_bake", "tools/impostor/bake.py")
    player_class = load_script("perf_gate", "scripts/perf_gate.py").Player
    with tempfile.TemporaryDirectory(prefix="impostor-forest-", dir=out) as temp:
        scenes, triangles = cases(Path(temp), baker)
        results = measure(args.player.resolve(), scenes, triangles, out, player_class,
                          args.frames, args.warmup, args.validation)
    (out / "profile.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    sheet(out)
    if args.validation and any(not row["validation_layer_active"] or row["validation_errors"]
                               for row in results.values()):
        raise SystemExit("Vulkan validation failed")


if __name__ == "__main__":
    main()
