#!/usr/bin/env python3
"""Experiment D measurements: the three prop recipes through the Release yunreal_player over MCP.

1. mesh.generate (repeated, median timings) and mesh.lint of the exported .glb
2. the .glb files checked offline: unit normals, unit tangents orthogonal to them with w = +-1,
   finite UVs, meter-scale bounds
3. a scene that references the .glb files is loaded fresh with Vulkan validation on, profiled and
   captured per prop (lit / albedo / normal AOVs)

Standard library only. Usage from the repository root, with the Vulkan SDK on PATH:
    python docs/experiments/exp_d_manifold_lint/measure.py <work_dir> [repeats]
"""
import json
import math
import shutil
import statistics
import struct
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
BUILD = REPO / "build" / "windows-msvc-release"

PROPS = [
    # name, recipe, entity position, camera position, camera pitch, expected height (m)
    ("jeju_jeongnang_wall", "jeju_jeongnang_wall.json", [0, 0, 0], [0, 1.5, 6.2], -8, 1.3),
    ("table_bench", "table_bench.json", [12, 0, 0], [12, 1.5, 3.1], -20, 0.75),
    ("lighthouse_lantern", "lighthouse_lantern.json", [24, 0, 0], [24, 2.0, 7.0], -4, 3.59),
]


def exe(name):
    found = sorted(BUILD.rglob(name))
    if not found:
        sys.exit(f"{name} not built under {BUILD}")
    return str(found[0])


class Mcp:
    def __init__(self, scene, validation=True, width=1280, height=720):
        args = [exe("yunreal_player.exe"), "--headless", "--mcp", "--width", str(width), "--height", str(height),
                "--scene", str(scene)]
        if not validation:
            args.append("--no-validation")
        self.proc = subprocess.Popen(args, cwd=REPO, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL, text=True, encoding="utf-8")
        self.next_id = 0

    def call(self, tool, arguments, allow_error=False):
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
            text = result["content"][0]["text"]
            if result.get("isError"):
                if allow_error:
                    return {"error": text}
                sys.exit(f"{tool}: {text}")
            return json.loads(text)

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=180)


def camera(entity_id, position, pitch, primary=False):
    return {"id": entity_id, "components": {
        "Transform": {"position": position, "rotation_euler_deg": [pitch, 0, 0]},
        "Camera": {"fov_deg": 55.0, "primary": primary},
        "PostProcessVolume": {"auto_exposure_enabled": False, "motion_blur_enabled": False}}}


def write_scene(path, mesh_for):
    entities = [camera(f"Cam_{name}", cam, pitch, i == 0) for i, (name, _, _, cam, pitch, _) in enumerate(PROPS)]
    entities.append({"id": "Sun", "components": {"Transform": {"rotation_euler_deg": [-40, 35, 0]},
                                                 "DirectionalLight": {"intensity_lux": 20000.0}}})
    entities.append({"id": "Ground", "components": {
        "Transform": {"position": [12, -0.25, -2], "scale": [80, 0.5, 30]},
        "MeshRenderer": {"mesh": "procedural://cube"}}})
    for name, _, pos, _, _, _ in PROPS:
        entities.append({"id": name, "components": {"Transform": {"position": pos},
                                                    "MeshRenderer": {"mesh": mesh_for(name)}}})
    path.write_text(json.dumps({"version": "1.0", "entities": entities}, indent=1), encoding="utf-8")


# ---- offline .glb checks -------------------------------------------------------------------

def read_glb(path):
    data = path.read_bytes()
    magic, version, length = struct.unpack_from("<III", data, 0)
    assert magic == 0x46546C67 and version == 2 and length == len(data)
    json_len, json_type = struct.unpack_from("<II", data, 12)
    assert json_type == 0x4E4F534A
    doc = json.loads(data[20:20 + json_len])
    bin_off = 20 + json_len
    bin_len, bin_type = struct.unpack_from("<II", data, bin_off)
    assert bin_type == 0x004E4942
    blob = data[bin_off + 8: bin_off + 8 + bin_len]
    width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

    def accessor(i):
        a = doc["accessors"][i]
        view = doc["bufferViews"][a["bufferView"]]
        n = a["count"] * width[a["type"]]
        fmt = "<%d%s" % (n, "f" if a["componentType"] == 5126 else "I")
        flat = struct.unpack_from(fmt, blob, view.get("byteOffset", 0))
        k = width[a["type"]]
        return [flat[j:j + k] for j in range(0, n, k)] if k > 1 else list(flat)

    return doc, accessor


def check_glb(path):
    doc, accessor = read_glb(path)
    worst = {"normal_len_err": 0.0, "tangent_len_err": 0.0, "n_dot_t": 0.0}
    bad_w = bad_uv = 0
    lo = [math.inf] * 3
    hi = [-math.inf] * 3
    vertices = triangles = 0
    materials = len(doc.get("materials", []))
    for mesh in doc["meshes"]:
        for prim in mesh["primitives"]:
            attrs = prim["attributes"]
            pos = accessor(attrs["POSITION"])
            nrm = accessor(attrs["NORMAL"])
            tan = accessor(attrs["TANGENT"])
            uvs = accessor(attrs["TEXCOORD_0"])
            idx = accessor(prim["indices"])
            vertices += len(pos)
            triangles += len(idx) // 3
            assert max(idx) < len(pos)
            for p in pos:
                for c in range(3):
                    lo[c] = min(lo[c], p[c])
                    hi[c] = max(hi[c], p[c])
            for n, t, uv in zip(nrm, tan, uvs):
                nl = math.sqrt(sum(c * c for c in n))
                tl = math.sqrt(sum(c * c for c in t[:3]))
                worst["normal_len_err"] = max(worst["normal_len_err"], abs(nl - 1))
                worst["tangent_len_err"] = max(worst["tangent_len_err"], abs(tl - 1))
                worst["n_dot_t"] = max(worst["n_dot_t"], abs(sum(a * b for a, b in zip(n, t[:3]))))
                bad_w += t[3] not in (1.0, -1.0)
                bad_uv += not all(math.isfinite(c) for c in uv)
    return {"meshes": len(doc["meshes"]), "materials": materials, "vertices": vertices, "triangles": triangles,
            "bounds_min": [round(v, 4) for v in lo], "bounds_max": [round(v, 4) for v in hi],
            "size_m": [round(hi[c] - lo[c], 4) for c in range(3)], "bad_tangent_w": bad_w, "bad_uv": bad_uv,
            **{k: float(f"{v:.2e}") for k, v in worst.items()}}


def read_png(png_path):
    """Decoded RGBA8 rows of a PNG (8-bit RGBA, all five filter types)."""
    import zlib
    data = png_path.read_bytes()
    pos = 8
    width = height = 0
    idat = b""
    while pos < len(data):
        length, tag = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + length]
        if tag == b"IHDR":
            width, height, depth, color = struct.unpack_from(">IIBB", body)
            assert depth == 8 and color == 6
        elif tag == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * 4
    rows = []
    prev = bytearray(stride)
    i = 0
    for _ in range(height):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - 4] if x >= 4 else 0
            b = prev[x]
            c = prev[x - 4] if x >= 4 else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(line)
        prev = line
    return rows, width, height


# ---- injected defects (same geometry as tests/unit/asset/test_mesh_lint.cpp) -----------------

def box_part(name, size, center):
    return {"name": name, "shape": {"op": "translate", "offset": center, "children": [{"op": "box", "size": size}]}}


def table(lift=0.0):
    legs = [box_part(f"leg{i}", [0.05, 0.7, 0.05], [x, 0.35 + lift, z])
            for i, (x, z) in enumerate(((-0.45, -0.25), (-0.45, 0.25), (0.45, -0.25), (0.45, 0.25)))]
    return legs + [box_part("top", [1.0, 0.04, 0.6], [0, 0.72 + lift, 0])]


def shell(wall):
    inner = 0.3 - 2 * wall
    return [{"name": "glass", "shape": {"op": "translate", "offset": [0, 0.15, 0], "children": [
        {"op": "difference", "children": [{"op": "box", "size": [0.3, 0.3, 0.3]},
                                          {"op": "box", "size": [inner, inner, inner]}]}]}}]


DEFECTS = [
    # label, defective parts, fixed parts
    ("2cm_penetration",
     [box_part("crate_a", [0.5, 0.4, 0.5], [0, 0.2, 0]), box_part("crate_b", [0.5, 0.4, 0.5], [0.48, 0.2, 0])],
     [box_part("crate_a", [0.5, 0.4, 0.5], [0, 0.2, 0]), box_part("crate_b", [0.5, 0.4, 0.5], [0.5, 0.2, 0])]),
    ("thin_wall_2mm", shell(0.002), shell(0.01)),
    ("floating_4cm", table() + [box_part("vase", [0.1, 0.1, 0.1], [0, 0.83, 0])],
     table() + [box_part("vase", [0.1, 0.1, 0.1], [0, 0.79, 0])]),
    ("floating_1mm", table() + [box_part("cup", [0.08, 0.1, 0.08], [0.2, 0.791, 0.1])],
     table() + [box_part("cup", [0.08, 0.1, 0.08], [0.2, 0.79, 0.1])]),
    ("floating_1mm_whole_table", table(0.001), table()),
    ("detached_5cm", [box_part("post", [0.1, 2, 0.1], [0, 1, 0]), box_part("lamp", [0.1, 0.1, 0.1], [0.15, 1.8, 0])],
     [box_part("post", [0.1, 2, 0.1], [0, 1, 0]), box_part("lamp", [0.1, 0.1, 0.1], [0.1, 1.8, 0])]),
]


def measure_defects(mcp):
    out = {}
    for label, bad, fixed in DEFECTS:
        r = mcp.call("mesh.lint", {"recipe": {"parts": bad}})
        f = mcp.call("mesh.lint", {"recipe": {"parts": fixed}})
        out[label] = {"defects": [{k: d[k] for k in ("type", "part", "other_part", "value")}
                                  for d in r["lint"]["defects"]],
                      "lint_ms": round(r["lint"]["lint_ms"], 3),
                      "fixed_defects": len(f["lint"]["defects"])}
    return out


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    work = Path(sys.argv[1]).resolve()
    repeats = int(sys.argv[2]) if len(sys.argv) > 2 else 5
    scene_dir = work / "scenes"
    if work.exists():
        shutil.rmtree(work)
    (scene_dir / "recipes").mkdir(parents=True)
    for _, recipe, *_ in PROPS:
        shutil.copy(HERE / "recipes" / recipe, scene_dir / "recipes" / recipe)
    results = {}

    # 1. Generation through MCP in the Release player (placeholder cubes in the scene).
    write_scene(scene_dir / "generate.yun.scene.json", lambda name: "procedural://cube")
    mcp = Mcp(scene_dir / "generate.yun.scene.json", validation=False)
    for name, recipe, *_ in PROPS:
        runs = []
        for _ in range(repeats):
            t0 = time.perf_counter()
            r = mcp.call("mesh.generate", {"recipe_path": f"recipes/{recipe}", "output_path": f"props/{name}.glb",
                                           "strict": True, "overwrite": True})
            r["wall_ms"] = (time.perf_counter() - t0) * 1000.0
            runs.append(r)
        last = runs[-1]
        assert last["exported"], last
        lint_glb = mcp.call("mesh.lint", {"glb_path": f"props/{name}.glb"})
        if "defects" not in results:
            results["defects"] = measure_defects(mcp)
        results[name] = {
            "parts": last["part_count"], "triangles": last["triangle_count"], "vertices": last["vertex_count"],
            "bytes": last["bytes"], "lint_defects": len(last["lint"]["defects"]),
            "contacts": last["lint"]["contact_count"], "grounded": len(last["lint"]["grounded_parts"]),
            **{k: round(statistics.median(r[k] for r in runs), 2)
               for k in ("build_ms", "lint_ms", "export_ms", "total_ms", "wall_ms")},
            "glb_lint_defects": len(lint_glb["lint"]["defects"]), "glb_lint_parts": lint_glb["part_count"],
        }
    mcp.close()

    # 2. Offline checks of the exported files.
    for name, *_rest in PROPS:
        results[name]["glb"] = check_glb(scene_dir / "props" / f"{name}.glb")

    # 3. A fresh scene that references the .glb files, validation on.
    write_scene(scene_dir / "props.yun.scene.json", lambda name: f"props/{name}.glb")
    mcp = Mcp(scene_dir / "props.yun.scene.json", validation=True)
    inspect = mcp.call("scene.inspect", {})
    warnings = inspect.get("warnings", []) if isinstance(inspect, dict) else []
    for name, _, _, _, _, height in PROPS:
        out = work / "captures" / name
        mcp.call("render.capture_aov", {"width": 1280, "height": 720, "aovs": ["lit", "albedo", "normal"],
                                        "output_dir": out.as_posix(), "frames": 16, "camera_entity": f"Cam_{name}"})
        profile = mcp.call("render.profile_frame", {"frames": 30, "camera_entity": f"Cam_{name}"})
        rows, w, h = read_png(out / "albedo.png")
        covered = sum(1 for row in rows for x in range(3, w * 4, 4) if row[x] > 0) / (w * h)
        nrows, _, _ = read_png(out / "normal.png")
        lengths = []
        for y in range(0, h, 8):
            for x in range(0, w, 8):
                if rows[y][x * 4 + 3] > 0:
                    n = [nrows[y][x * 4 + c] / 127.5 - 1 for c in range(3)]
                    lengths.append(math.sqrt(sum(c * c for c in n)))
        results[name]["render"] = {
            "validation_errors": profile["validation_errors"], "gpu_ms": round(profile["total_gpu_ms"], 3),
            "p50_ms": round(profile["p50_ms"], 3), "albedo_coverage": round(covered, 4),
            "normal_aov_len_median": round(statistics.median(lengths), 4) if lengths else None,
            "expected_height_m": height,
            "height_ok": abs(results[name]["glb"]["size_m"][1] - height) < 0.01,
        }
    results["scene_warnings"] = warnings
    mcp.close()
    print(json.dumps(results, indent=1))
    (work / "results.json").write_text(json.dumps(results, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
