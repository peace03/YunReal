#!/usr/bin/env python3
"""Offline LOD visual check and GPU-cost estimate for GLB files (CPU only, no Blender).

The two warning heuristics (silhouette difference, local colour change) and the RGBA8 mip-chain
texture estimate are adapted (rewritten) from Rare-Works/game-assets docs/lod-quality.md and
docs/texture-memory.md (MIT, see LICENSE). They were tuned upstream for web assets viewed with
Blender; they are warnings, not YunReal pass/fail budgets.

  python -X utf8 -B tools/lod_qa/lod_qa.py original.glb lod1.glb [lod2.glb ...] [--json out.json]

Limits: triangle lists only, static pose, flat unlit base colour, no Draco / meshopt / sparse data.
Only embedded (bufferView) images are read; external URIs are ignored.
"""
from __future__ import annotations

import argparse
import io
import json
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

SIZE = 512
VIEWS_DEG = (0.0, 120.0, 240.0)
ELEVATION_DEG = 12.0
SILHOUETTE_FLAG = 0.02      # upstream: foreground in only one picture
PATCH_STEPS = 80            # upstream: channel distance outside the 5x5 original range
PATCH_PIXELS = 20           # upstream: pixels within one 9x9 patch
DTYPES = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
WIDTHS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def read_glb(path: Path) -> tuple[dict, bytes]:
    data = path.read_bytes()
    magic, version, _ = struct.unpack_from("<4sII", data, 0)
    if magic != b"glTF" or version != 2:
        raise ValueError(f"{path.name}: not a GLB 2.0 file")
    doc, blob, pos = None, b"", 12
    while pos < len(data):
        length, kind = struct.unpack_from("<I4s", data, pos)
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"JSON":
            doc = json.loads(chunk)
        elif kind == b"BIN\x00":
            blob = chunk
        pos += 8 + length
    if doc is None:
        raise ValueError(f"{path.name}: no JSON chunk")
    return doc, blob


def accessor(doc: dict, blob: bytes, index: int) -> np.ndarray:
    a = doc["accessors"][index]
    if "sparse" in a or "bufferView" not in a:
        raise ValueError("sparse or compressed accessors are not supported")
    view = doc["bufferViews"][a["bufferView"]]
    dtype, width = np.dtype(DTYPES[a["componentType"]]), WIDTHS[a["type"]]
    item = dtype.itemsize * width
    stride = view.get("byteStride", item)
    start = view.get("byteOffset", 0) + a.get("byteOffset", 0)
    raw = np.frombuffer(blob, np.uint8, count=stride * (a["count"] - 1) + item, offset=start)
    rows = raw[(np.arange(a["count"])[:, None] * stride + np.arange(item)).ravel()]
    out = rows.view(dtype).reshape(a["count"], width)
    if a.get("normalized"):
        out = out / float(np.iinfo(dtype).max)
    return out


def node_matrix(node: dict) -> np.ndarray:
    if "matrix" in node:
        return np.array(node["matrix"], float).reshape(4, 4).T
    x, y, z, w = node.get("rotation", (0, 0, 0, 1))
    r = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                  [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                  [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
    m = np.eye(4)
    m[:3, :3] = r * np.array(node.get("scale", (1, 1, 1)), float)
    m[:3, 3] = node.get("translation", (0, 0, 0))
    return m


def load_image(doc: dict, blob: bytes, index: int) -> np.ndarray | None:
    image = doc["images"][index]
    if "bufferView" not in image:
        return None
    view = doc["bufferViews"][image["bufferView"]]
    start = view.get("byteOffset", 0)
    with Image.open(io.BytesIO(blob[start:start + view["byteLength"]])) as picture:
        return np.asarray(picture.convert("RGB"))


def load(path: Path) -> dict:
    """Flatten the default scene into draws: world positions, uvs, triangles, colour, texture."""
    doc, blob = read_glb(path)
    draws, images = [], {}
    nodes = doc.get("nodes", [])
    scene = doc.get("scenes", [{}])[doc.get("scene", 0)]
    stack = [(i, np.eye(4)) for i in scene.get("nodes", range(len(nodes)))]
    while stack:
        index, parent = stack.pop()
        node = nodes[index]
        world = parent @ node_matrix(node)
        stack += [(c, world) for c in node.get("children", [])]
        if "mesh" not in node:
            continue
        for prim in doc["meshes"][node["mesh"]]["primitives"]:
            if prim.get("mode", 4) != 4:
                raise ValueError(f"{path.name}: only triangle lists are supported")
            pos = accessor(doc, blob, prim["attributes"]["POSITION"]).astype(float)
            pos = pos @ world[:3, :3].T + world[:3, 3]
            idx = (accessor(doc, blob, prim["indices"]).ravel().astype(np.int64)
                   if "indices" in prim else np.arange(len(pos)))
            uv = (accessor(doc, blob, prim["attributes"]["TEXCOORD_0"]).astype(float)
                  if "TEXCOORD_0" in prim["attributes"] else np.zeros((len(pos), 2)))
            material = doc.get("materials", [{}])[prim.get("material", 0)]
            pbr = material.get("pbrMetallicRoughness", {})
            colour = np.array(pbr.get("baseColorFactor", (1, 1, 1, 1))[:3], float)
            texture = None
            if "baseColorTexture" in pbr:
                source = doc["textures"][pbr["baseColorTexture"]["index"]].get("source")
                if source is not None:
                    if source not in images:
                        images[source] = load_image(doc, blob, source)
                    texture = images[source]
            draws.append({"pos": pos, "uv": uv, "tris": idx.reshape(-1, 3), "colour": colour, "texture": texture,
                          "double_sided": bool(material.get("doubleSided", False))})
    if not draws:
        raise ValueError(f"{path.name}: no mesh in the default scene")
    sizes = []
    for i in range(len(doc.get("images", []))):
        pixels = images.get(i)
        if pixels is None:
            pixels = load_image(doc, blob, i)
        if pixels is not None:
            sizes.append((pixels.shape[1], pixels.shape[0]))
    return {"draws": draws, "texture_sizes": sizes}


def mip_bytes(width: int, height: int) -> int:
    total = 0
    while True:
        total += width * height * 4
        if width == 1 and height == 1:
            return total
        width, height = max(width // 2, 1), max(height // 2, 1)


def cost(model: dict) -> dict:
    return {
        "draws": len(model["draws"]),
        "triangles": sum(len(d["tris"]) for d in model["draws"]),
        "vertices": sum(len(d["pos"]) for d in model["draws"]),
        "texture_mib_with_mips": round(sum(mip_bytes(*s) for s in model["texture_sizes"]) / 2**20, 3),
    }


def view_matrix(azimuth_deg: float) -> np.ndarray:
    a, e = np.radians(azimuth_deg), np.radians(ELEVATION_DEG)
    ry = np.array([[np.cos(a), 0, -np.sin(a)], [0, 1, 0], [np.sin(a), 0, np.cos(a)]])
    rx = np.array([[1, 0, 0], [0, np.cos(e), -np.sin(e)], [0, np.sin(e), np.cos(e)]])
    return rx @ ry


def render(model: dict, view: np.ndarray, centre: np.ndarray, half: float) -> tuple[np.ndarray, np.ndarray]:
    """Orthographic z-buffer rasterizer. Returns (rgb uint8, coverage bool)."""
    rgb = np.zeros((SIZE, SIZE, 3), np.uint8)
    depth = np.full((SIZE, SIZE), -np.inf)
    for draw in model["draws"]:
        p = (draw["pos"] - centre) @ view.T
        screen = np.stack([(p[:, 0] / half + 1) * SIZE / 2, (1 - p[:, 1] / half) * SIZE / 2], 1)
        texture = draw["texture"]
        for tri in draw["tris"]:
            a, b, c = screen[tri]
            area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            # Screen y points down, so a front face (CCW in the world) has negative area.
            if abs(area) < 1e-12 or (area > 0 and not draw["double_sided"]):
                continue
            lo = np.clip(np.floor(screen[tri].min(0)).astype(int), 0, SIZE - 1)
            hi = np.clip(np.ceil(screen[tri].max(0)).astype(int), 0, SIZE - 1)
            xs, ys = np.meshgrid(np.arange(lo[0], hi[0] + 1) + 0.5, np.arange(lo[1], hi[1] + 1) + 0.5)
            w0 = ((b[0] - xs) * (c[1] - ys) - (b[1] - ys) * (c[0] - xs)) / area
            w1 = ((c[0] - xs) * (a[1] - ys) - (c[1] - ys) * (a[0] - xs)) / area
            w2 = 1 - w0 - w1
            inside = (w0 >= -1e-9) & (w1 >= -1e-9) & (w2 >= -1e-9)
            if not inside.any():
                continue
            z = w0 * p[tri[0], 2] + w1 * p[tri[1], 2] + w2 * p[tri[2], 2]
            yi, xi = ys.astype(int), xs.astype(int)
            win = inside & (z > depth[yi, xi])
            if not win.any():
                continue
            yw, xw = yi[win], xi[win]
            depth[yw, xw] = z[win]
            colour = np.broadcast_to(draw["colour"] * 255, (len(yw), 3))
            if texture is not None:
                uv = (w0[win, None] * draw["uv"][tri[0]] + w1[win, None] * draw["uv"][tri[1]]
                      + w2[win, None] * draw["uv"][tri[2]])
                th, tw = texture.shape[:2]
                tx = (np.floor(uv[:, 0] * tw).astype(int)) % tw
                ty = (np.floor(uv[:, 1] * th).astype(int)) % th
                colour = texture[ty, tx] * draw["colour"]
            rgb[yw, xw] = np.clip(colour, 0, 255).astype(np.uint8)
    return rgb, np.isfinite(depth)


def _filter(a: np.ndarray, size: int, op) -> np.ndarray:
    pad = size // 2
    padded = np.pad(a, [(pad, pad), (pad, pad)], mode="edge")
    windows = np.lib.stride_tricks.sliding_window_view(padded, (size, size))
    return op(windows, axis=(-1, -2))


def colour_patch_peak(ref: np.ndarray, ref_mask: np.ndarray, test: np.ndarray, test_mask: np.ndarray) -> int:
    """Most pixels in any 9x9 patch whose colour leaves the original 5x5 range by PATCH_STEPS."""
    interior = _filter((ref_mask & test_mask).astype(np.uint8), 5, np.min).astype(bool)  # 2 px margin
    off = np.zeros(ref_mask.shape, bool)
    for c in range(3):
        channel, value = ref[..., c].astype(int), test[..., c].astype(int)
        off |= (value > _filter(channel, 5, np.max) + PATCH_STEPS) | (value < _filter(channel, 5, np.min) - PATCH_STEPS)
    return int(_filter((off & interior).astype(int), 9, np.sum).max())


def compare(original: dict, lod: dict) -> dict:
    points = np.concatenate([d["pos"] for d in original["draws"]])
    centre = (points.min(0) + points.max(0)) / 2
    half = float(np.linalg.norm(points - centre, axis=1).max()) * 1.05 or 1.0   # framed by the original
    worst_silhouette, worst_patch, seen = 0.0, 0, 0
    for azimuth in VIEWS_DEG:
        view = view_matrix(azimuth)
        ref, ref_mask = render(original, view, centre, half)
        test, test_mask = render(lod, view, centre, half)
        union = int((ref_mask | test_mask).sum())
        if union == 0:              # e.g. a single-sided card seen from behind
            continue
        seen += 1
        worst_silhouette = max(worst_silhouette, float((ref_mask ^ test_mask).sum()) / union)
        worst_patch = max(worst_patch, colour_patch_peak(ref, ref_mask, test, test_mask))
    if not seen:
        raise ValueError("nothing visible in any view")
    flags = []
    if worst_silhouette >= SILHOUETTE_FLAG:
        flags.append("silhouette")
    if worst_patch >= PATCH_PIXELS:
        flags.append("colour")
    return {"silhouette_diff": round(worst_silhouette, 5), "colour_patch_pixels": worst_patch, "flags": flags}


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("original", type=Path)
    p.add_argument("lods", type=Path, nargs="*")
    p.add_argument("--json", type=Path)
    args = p.parse_args(argv)
    try:
        original = load(args.original)
        report = {"original": {"file": args.original.name, **cost(original)}, "lods": []}
        for path in args.lods:
            model = load(path)
            report["lods"].append({"file": path.name, **cost(model), **compare(original, model)})
    except (OSError, ValueError, KeyError, IndexError, struct.error) as error:
        print(f"lod_qa: {error}", file=sys.stderr)
        return 2
    text = json.dumps(report, indent=2)
    if args.json:
        args.json.write_text(text + "\n", encoding="utf-8")
    print(text)
    return 1 if any(lod["flags"] for lod in report["lods"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
