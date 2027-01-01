"""Bake a glTF/GLB impostor with YunReal's headless Vulkan foliage baker."""

import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def entity(name, **components):
    return {"id": name, "name": name, "components": components}


def bake_scene(mesh, heightmap):
    return {"version": "1.0", "entities": [
        entity("camera", Transform={"position": [0, 4, 8]}, Camera={"primary": True}),
        entity("ground", Transform={"position": [-16, 0, -16]}, Terrain={
            "heightmap": heightmap.as_posix(), "heightmap_width": 17, "heightmap_height": 17,
            "sample_spacing_m": 2, "height_scale": 1, "layers": [{}], "generate_collider": False,
        }, FoliageField={"area_min": [0, 0], "area_max": [32, 32], "species": [{
            "mesh": mesh.as_posix(), "density_per_m2": 0, "lod1_distance_m": 1,
            "impostor_distance_m": 2, "cull_distance_m": 1000,
            "placements_on_terrain": False, "placements": [{"position": [16, 0, 16]}],
        }]}),
    ]}


def preprocess(player, scene, stage, grid):
    requests = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call",
         "params": {"name": "scene.prewarm", "arguments": {"frames": 1}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
         "params": {"name": "render.profile_frame", "arguments": {"frames": 1, "warmup_frames": 0}}},
    ]
    env = dict(os.environ, YR_IMPOSTOR_PDO="1", YR_IMPOSTOR_GRID=str(grid), YR_IMPOSTOR_BAKE_DIR=str(stage))
    result = subprocess.run(
        [str(player), "--mcp", "--scene", str(scene), "--width", "320", "--height", "180"],
        cwd=ROOT, env=env, input="".join(json.dumps(request) + "\n" for request in requests),
        encoding="utf-8", capture_output=True,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
    )
    if result.returncode:
        raise RuntimeError(result.stderr)
    responses = {reply.get("id"): reply for reply in map(json.loads, result.stdout.splitlines())}
    for request in requests:
        response = responses.get(request["id"], {})
        reply = response.get("result", {})
        if not reply or reply.get("isError"):
            raise RuntimeError(f"Impostor bake failed: {response}\n{result.stderr}")
    profile = json.loads(responses[2]["result"]["content"][0]["text"])
    if profile["validation_errors"] or not (stage / "metadata.json").is_file():
        raise RuntimeError(f"Impostor atlas missing or Vulkan validation failed:\n{result.stderr}")
    return {"validation_layer_active": profile["validation_layer_active"],
            "validation_errors": profile["validation_errors"]}


def separate_atlases(stage, grid, validation):
    metadata_path = stage / "metadata.json"
    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    size = grid * metadata["cell_px"]
    albedo = (stage / "albedo.rgba8").read_bytes()
    packed_path = stage / "surface.rgba16f"
    packed = packed_path.read_bytes()
    if (metadata["grid_size"] != grid or len(albedo) != size * size * 4
            or len(packed) != size * size * 8 or not math.isfinite(metadata["bounds_radius"])
            or metadata["bounds_radius"] <= 0):
        raise ValueError("Inconsistent impostor atlas dimensions or bounds")
    if not any(albedo[3::4]):
        raise ValueError("Impostor atlas has no covered texels")
    normal = bytearray(size * size * 6)
    depth = bytearray(size * size * 4)
    for index, (x, y, thickness, z) in enumerate(struct.iter_unpack("<4e", packed)):
        struct.pack_into("<3e", normal, index * 6, x, y, thickness)
        struct.pack_into("<f", depth, index * 4, z)
    (stage / "normal_thickness.rgb16f").write_bytes(normal)
    (stage / "depth.r32f").write_bytes(depth)
    packed_path.unlink()
    metadata.update({
        "version": 1, "projection": "hemi-octahedral-y-up", "width": size, "height": size,
        "row_order": "top-to-bottom", "byte_order": "little-endian",
        "albedo": {"file": "albedo.rgba8", "format": "linear RGBA8_UNORM", "alpha": "coverage"},
        "normal": {"file": "normal_thickness.rgb16f", "format": "RGB16_FLOAT",
                   "channels": ["cell_right", "cell_up", "leaf_thickness"]},
        "depth": {"file": "depth.r32f", "format": "R32_FLOAT", "near": 0, "far": 1,
                  "span_m": 2 * metadata["bounds_radius"]},
        "vulkan": validation,
    })
    metadata_path.write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mesh", type=Path)
    parser.add_argument("--out", required=True, type=Path, help="New output directory")
    parser.add_argument("--player", required=True, type=Path)
    parser.add_argument("--grid", type=int, choices=(8, 12), default=8)
    args = parser.parse_args()
    mesh, player, out = args.mesh.resolve(), args.player.resolve(), args.out.resolve()
    if mesh.suffix.lower() not in {".gltf", ".glb"} or not mesh.is_file():
        parser.error("mesh must be an existing glTF or GLB")
    if not player.is_file() or out.exists():
        parser.error("player must exist and output directory must be new")

    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="impostor-", dir=out.parent) as temp:
        work = Path(temp)
        stage = work / "atlas"
        stage.mkdir()
        heightmap = work / "ground.r16"
        heightmap.write_bytes(bytes(17 * 17 * 2))
        scene = work / "bake.yun.scene.json"
        scene.write_text(json.dumps(bake_scene(mesh, heightmap)), encoding="utf-8")
        validation = preprocess(player, scene, stage, args.grid)
        separate_atlases(stage, args.grid, validation)
        stage.rename(out)


if __name__ == "__main__":
    main()
