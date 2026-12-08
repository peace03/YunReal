#!/usr/bin/env python3
"""Experiment C measurements: distance LOD on/off and RGBA8 vs BC5/BC7 texture memory.

Runs the Release yunreal_player in headless MCP mode against generated scenes (standard library
only). Usage from the repository root, with the Vulkan SDK on PATH:
    python docs/experiments/exp_c_lod_bc_compression/measure.py <work_dir> [lod] [textures]
"""
import json
import math
import random
import statistics
import struct
import subprocess
import sys
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
BUILD = REPO / "build" / "windows-msvc-release"


def exe(name):
    found = sorted(BUILD.rglob(name))
    if not found:
        sys.exit(f"{name} not built under {BUILD}")
    return str(found[0])


def write_png(path, size, texel):
    raw = bytearray()
    for y in range(size):
        raw.append(0)
        for x in range(size):
            raw.extend(texel(x, y))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b""))


def write_rock(folder, rings=160, sectors=160):
    """A bumpy sphere (~50k triangles) with smooth normals."""
    def radius(theta, phi):
        return 1.0 + 0.08 * math.sin(5 * theta) * math.cos(7 * phi) + 0.03 * math.sin(13 * phi + 3 * theta)

    positions = []
    for r in range(rings + 1):
        theta = math.pi * r / rings
        for s in range(sectors + 1):
            phi = 2 * math.pi * s / sectors
            k = radius(theta, phi)
            positions.append((k * math.sin(theta) * math.cos(phi), k * math.cos(theta),
                              k * math.sin(theta) * math.sin(phi)))
    indices = []
    row = sectors + 1
    for r in range(rings):
        for s in range(sectors):
            a, b = r * row + s, (r + 1) * row + s
            if r != 0:
                indices += [a, a + 1, b]
            if r != rings - 1:
                indices += [a + 1, b + 1, b]
    normals = [[0.0, 0.0, 0.0] for _ in positions]
    for i in range(0, len(indices), 3):
        p0, p1, p2 = (positions[j] for j in indices[i:i + 3])
        u = [p1[c] - p0[c] for c in range(3)]
        v = [p2[c] - p0[c] for c in range(3)]
        n = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        for j in indices[i:i + 3]:
            for c in range(3):
                normals[j][c] += n[c]
    # Weld the seam and pole normals.
    sums = {}
    keys = [tuple(round(c, 5) for c in p) for p in positions]
    for key, n in zip(keys, normals):
        total = sums.setdefault(key, [0.0, 0.0, 0.0])
        for c in range(3):
            total[c] += n[c]
    flat_n = []
    for key in keys:
        n = sums[key]
        length = math.sqrt(sum(c * c for c in n)) or 1.0
        flat_n += [c / length for c in n]
    flat_p = [c for p in positions for c in p]
    uvs = []
    for r in range(rings + 1):
        for s in range(sectors + 1):
            uvs += [s / sectors, r / rings]
    blobs = [struct.pack(f"<{len(flat_p)}f", *flat_p), struct.pack(f"<{len(flat_n)}f", *flat_n),
             struct.pack(f"<{len(uvs)}f", *uvs), struct.pack(f"<{len(indices)}I", *indices)]
    (folder / "rock.bin").write_bytes(b"".join(blobs))
    views, offset = [], 0
    for blob in blobs:
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(blob)})
        offset += len(blob)
    count = len(positions)
    lo = [min(p[c] for p in positions) for c in range(3)]
    hi = [max(p[c] for p in positions) for c in range(3)]
    (folder / "rock.gltf").write_text(json.dumps({
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}],
        "buffers": [{"uri": "rock.bin", "byteLength": offset}], "bufferViews": views,
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3", "min": lo, "max": hi},
            {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": count, "type": "VEC2"},
            {"bufferView": 3, "componentType": 5125, "count": len(indices), "type": "SCALAR"}]}))
    return len(indices) // 3


def base_entities(camera_position, pitch):
    return [
        {"id": "Cam", "components": {
            "Transform": {"position": camera_position, "rotation_euler_deg": [pitch, 0, 0]},
            "Camera": {"fov_deg": 60.0, "primary": True},
            "PostProcessVolume": {"auto_exposure_enabled": False, "motion_blur_enabled": False}}},
        {"id": "Sun", "components": {"Transform": {"rotation_euler_deg": [-45, 30, 0]},
                                     "DirectionalLight": {"intensity_lux": 20000.0}}},
    ]


def lod_scene(path, enabled, side=20):
    rng = random.Random(7)
    entities = base_entities([0, 8, 12], -12)
    entities.append({"id": "Ground", "components": {
        "Transform": {"position": [0, -1.5, -60], "scale": [160, 0.5, 160]},
        "MeshRenderer": {"mesh": "procedural://cube"}}})
    for z in range(side):
        for x in range(side):
            entities.append({"id": f"Rock_{x}_{z}", "components": {
                "Transform": {"position": [(x - (side - 1) / 2) * 5.0, 0, -z * 5.5],
                              "rotation_euler_deg": [0, rng.uniform(0, 360), 0]},
                "MeshRenderer": {"mesh": "rock.gltf", "lod_enabled": enabled}}})
    path.write_text(json.dumps({"version": "1.0", "entities": entities}))


class Mcp:
    def __init__(self, scene, validation):
        args = [exe("yunreal_player.exe"), "--headless", "--mcp", "--width", "1920", "--height", "1080",
                "--scene", str(scene)]
        if not validation:
            args.append("--no-validation")
        self.proc = subprocess.Popen(args, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, text=True, encoding="utf-8")
        self.next_id = 0

    def call(self, tool, arguments):
        self.next_id += 1
        self.proc.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.next_id, "method": "tools/call",
                                          "params": {"name": tool, "arguments": arguments}}) + "\n")
        self.proc.stdin.flush()
        while True:
            line = self.proc.stdout.readline()
            if not line:
                sys.exit(f"player exited during {tool}")
            if not line.startswith("{"):
                continue
            message = json.loads(line)
            if message.get("id") != self.next_id:
                continue
            result = message["result"]
            if result.get("isError"):
                sys.exit(f"{tool}: {result}")
            return json.loads(result["content"][0]["text"])

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=120)


def profile(scene, validation=False, repeats=7, frames=120):
    mcp = Mcp(scene, validation)
    reports = [mcp.call("render.profile_frame", {"frames": frames}) for _ in range(repeats)]
    mcp.close()

    def passes(report, needles):
        return [p for p in report["passes"] if any(n in p["pass_name"] for n in needles)]

    def median(values):
        return statistics.median(values)

    groups = {"gbuffer": ["gbuffer"], "shadow": ["csm", "shadow"]}
    out = {}
    for name, needles in groups.items():
        out[name + "_ms"] = median([sum(p["gpu_time_ms"] for p in passes(r, needles)) for r in reports])
        out[name + "_triangles"] = median([sum(p["triangles"] for p in passes(r, needles)) for r in reports])
    out["gpu_total_ms"] = median([r["total_gpu_ms"] for r in reports])
    out["frame_p50_ms"] = median([r["p50_ms"] for r in reports])
    out["frame_p95_ms"] = median([r["p95_ms"] for r in reports])
    out["validation_errors"] = max(r["validation_errors"] for r in reports)
    out["lod_instances"] = reports[-1]["mesh_lod_instances"]
    out["material_texture_bytes"] = reports[-1]["material_texture_bytes"]
    out["pass_names"] = [p["pass_name"] for p in reports[-1]["passes"]]
    return out


def capture(scene, out_dir, aovs):
    mcp = Mcp(scene, False)
    mcp.call("render.capture_aov", {"width": 1920, "height": 1080, "aovs": aovs,
                                    "output_dir": out_dir.as_posix(), "frames": 16})
    mcp.close()


def compare(a, b):
    done = subprocess.run([exe("yunreal_cli.exe"), "diff", "--candidate", str(a), "--golden", str(b),
                           "--threshold", "0.0"], cwd=REPO, capture_output=True, text=True, encoding="utf-8")
    return done.stdout.strip()


def measure_lod(work):
    triangles = write_rock(work)
    print(f"rock triangles: {triangles}")
    for name, enabled in (("lod_off", False), ("lod_on", True)):
        lod_scene(work / f"{name}.yun.scene.json", enabled)
    # Alternate off / on twice so clock drift does not favour either side.
    for round_i in range(2):
        for name in ("lod_off", "lod_on"):
            print(round_i, name, json.dumps(profile(work / f"{name}.yun.scene.json")))
    for name in ("lod_off", "lod_on"):
        print(name, "validation", json.dumps(profile(work / f"{name}.yun.scene.json", True, 1, 30)))
        capture(work / f"{name}.yun.scene.json", work / name, ["lit"])
    print("lit diff:", compare(work / "lod_on" / "lit.png", work / "lod_off" / "lit.png"))


def measure_textures(work, size=2048):
    def tile(x, y):
        return ((x // 64 + y // 64) % 2)

    sources = {
        "albedo": (lambda x, y: (180 if tile(x, y) else 90, (x * 255) // size, (y * 255) // size, 255), "bc7-srgb"),
        "normal": (lambda x, y: (int(128 + 60 * math.sin(x / 40)), int(128 + 60 * math.sin(y / 40)), 230, 255), "bc5"),
        "metallic_roughness": (lambda x, y: (0, 80 + (x % 128), 255 if tile(x, y) else 0, 255), "bc7"),
        "emissive": (lambda x, y: (40 if tile(x, y) else 0, 0, 0, 255), "bc7-srgb"),
        "occlusion": (lambda x, y: (160 + (y % 64), 0, 0, 255), "bc7"),
    }
    for slot, (texel, fmt) in sources.items():
        write_png(work / f"{slot}.png", size, texel)
        subprocess.run([exe("yunreal_cli.exe"), "texture", "compress", str(work / f"{slot}.png"),
                        "--out", str(work / f"{slot}.dds"), "--format", fmt], check=True, cwd=REPO)
    results = {}
    for kind in ("png", "dds"):
        (work / f"{kind}.yun.mat.json").write_text(json.dumps(
            {"version": "1.0", "textures": {slot: {"path": f"{slot}.{kind}"} for slot in sources}}))
        entities = base_entities([0, 0, 2.2], 0)
        entities.append({"id": "Box", "components": {"Transform": {"rotation_euler_deg": [20, 30, 0]},
                         "MeshRenderer": {"mesh": "procedural://cube", "material": f"{kind}.yun.mat.json"}}})
        scene = work / f"{kind}.yun.scene.json"
        scene.write_text(json.dumps({"version": "1.0", "entities": entities}))
        results[kind] = profile(scene, True, 1, 30)
        print(kind, json.dumps(results[kind]))
        capture(scene, work / kind, ["albedo", "lit"])
    a, b = results["png"]["material_texture_bytes"], results["dds"]["material_texture_bytes"]
    print(f"texture memory: RGBA8 {a} bytes ({a / 2**20:.2f} MiB), BC {b} bytes ({b / 2**20:.2f} MiB), "
          f"ratio {a / b:.3f}x")
    for aov in ("albedo", "lit"):
        print(aov, "diff:", compare(work / "dds" / f"{aov}.png", work / "png" / f"{aov}.png"))


if __name__ == "__main__":
    work_dir = Path(sys.argv[1]).resolve()
    work_dir.mkdir(parents=True, exist_ok=True)
    selected = sys.argv[2:] or ["lod", "textures"]
    if "lod" in selected:
        measure_lod(work_dir)
    if "textures" in selected:
        measure_textures(work_dir)
