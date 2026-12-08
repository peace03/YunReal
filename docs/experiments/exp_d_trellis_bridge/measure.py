#!/usr/bin/env python3
"""Offline measurement of `yunreal_cli trellis import` on synthetic generator-like input.

A bumpy sphere (no NORMAL / TANGENT) with textures of 2048 px, once as one UV atlas and once cut into
thousands of small UV charts like a generator's atlas. Standard library only; writes into a temporary
folder. Usage (repository root): python docs/experiments/exp_d_trellis_bridge/measure.py <yunreal_cli>
"""

import array
import json
import math
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

RINGS, SECTORS, TEXTURE = 512, 1024, 2048


def png(size, pixel):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            rows += bytes(pixel(x, y))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b""))


def textures():
    wave = lambda v: int(127.5 + 127.5 * math.sin(v / 37.0))
    return (png(TEXTURE, lambda x, y: (wave(x), wave(y), wave(x + y), 255)),
            png(TEXTURE, lambda x, y: (128 + (x % 64) // 4, 128 + (y % 64) // 4, 250, 255)),
            png(TEXTURE, lambda x, y: (255, wave(x * 3), 30, 255)))


def point(r, s):
    phi = math.pi * r / RINGS
    theta = 2 * math.pi * (s % SECTORS) / SECTORS
    ring = 0.0 if r in (0, RINGS) else math.sin(phi)
    radius = 0.5 * (1 + 0.03 * math.sin(9 * phi) * math.sin(11 * theta) * ring)
    x = 0.0 if ring == 0 else radius * ring * math.cos(theta)
    z = 0.0 if ring == 0 else -radius * ring * math.sin(theta)
    return x, radius * math.cos(phi), z


def mesh(chart):
    """`chart` quads per UV island side; 0 = one atlas."""
    positions, uvs, indices = array.array("f"), array.array("f"), array.array("I")
    size_r, size_s = (chart, chart) if chart else (RINGS, SECTORS)
    charts_r, charts_s = RINGS // size_r, SECTORS // size_s
    for cr in range(charts_r):
        for cs in range(charts_s):
            base = len(positions) // 3
            for r in range(size_r + 1):
                for s in range(size_s + 1):
                    positions.extend(point(cr * size_r + r, cs * size_s + s))
                    # Charts are inset into their atlas tile so every border is a real seam.
                    pad = 0.05 if chart else 0.0
                    u = (cs + pad + (1 - 2 * pad) * s / size_s) / charts_s
                    v = (cr + pad + (1 - 2 * pad) * r / size_r) / charts_r
                    uvs.extend((u, v))
            for r in range(size_r):
                for s in range(size_s):
                    a = base + r * (size_s + 1) + s
                    b = a + size_s + 1
                    if cr * size_r + r != 0:
                        indices.extend((a, b, a + 1))
                    if cr * size_r + r != RINGS - 1:
                        indices.extend((a + 1, b, b + 1))
    return positions, uvs, indices


def write_glb(path, chart, images):
    positions, uvs, indices = mesh(chart)
    blobs = [positions.tobytes(), uvs.tobytes(), indices.tobytes(), *images]
    views, binary = [], bytearray()
    for blob in blobs:
        binary += b"\0" * (-len(binary) % 4)
        views.append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(blob)})
        binary += blob
    binary += b"\0" * (-len(binary) % 4)
    count = len(positions) // 3
    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2, "material": 0}]}],
        "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0},
                                                "metallicRoughnessTexture": {"index": 2}},
                       "normalTexture": {"index": 1}}],
        "textures": [{"source": 0}, {"source": 1}, {"source": 2}],
        "images": [{"bufferView": 3 + i, "mimeType": "image/png"} for i in range(3)],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3",
             "min": [-0.52] * 3, "max": [0.52] * 3},
            {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC2"},
            {"bufferView": 2, "componentType": 5125, "count": len(indices), "type": "SCALAR"}],
        "bufferViews": views, "buffers": [{"byteLength": len(binary)}],
    }
    text = json.dumps(document).encode()
    text += b" " * (-len(text) % 4)
    path.write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(binary))
                     + struct.pack("<I4s", len(text), b"JSON") + text
                     + struct.pack("<I4s", len(binary), b"BIN\0") + bytes(binary))


def main():
    cli = Path(sys.argv[1]).resolve()
    images = textures()
    with tempfile.TemporaryDirectory() as temp:
        for label, chart in (("one atlas", 0), ("8x8-quad charts", 8)):
            source = Path(temp) / f"orb{chart}.glb"
            write_glb(source, chart, images)
            for budget in (50000, 15000):
                out = Path(temp) / f"out{chart}_{budget}"
                start = time.perf_counter()
                done = subprocess.run([str(cli), "trellis", "import", str(source), "--out", str(out),
                                       "--max-triangles", str(budget)], capture_output=True, text=True, check=False)
                seconds = time.perf_counter() - start
                if done.returncode:
                    print(done.stderr)
                    return 1
                report = json.loads((out / f"{source.stem}.bridge_report.json").read_text(encoding="utf-8"))
                print(json.dumps({
                    "input": label, "budget": budget, "seconds": round(seconds, 1),
                    "source": report["source"], "output": report["output"],
                    "budget_met": report["budget_met"], "simplify_error": report["simplify_error"],
                    "source_glb_bytes": source.stat().st_size,
                    "output_glb_bytes": (out / f"{source.stem}.glb").stat().st_size,
                    "dds_bytes": sum(t["dds_payload_bytes"] for t in report["textures"]),
                    "rgba8_bytes": sum(t["rgba8_bytes"] for t in report["textures"]),
                    "warnings": report["warnings"]}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
