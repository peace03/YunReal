"""Self-made test meshes (written here as GLB), measured with lod_qa.

  python -X utf8 -B tools/lod_qa/tests/test_lod_qa.py             # unit tests
  python -X utf8 -B tools/lod_qa/tests/test_lod_qa.py --report    # numbers
"""
from __future__ import annotations

import io
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import lod_qa  # noqa: E402


def write_glb(path: Path, pos, uv, tris, texture: np.ndarray | None = None,
              double_sided: bool = False) -> None:
    chunks: list[bytes] = []
    views: list[dict] = []

    def view(data: bytes) -> int:
        offset = sum(len(c) for c in chunks)
        chunks.append(data + b"\0" * (-len(data) % 4))
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data)})
        return len(views) - 1

    pos, uv, tris = np.asarray(pos, "<f4"), np.asarray(uv, "<f4"), np.asarray(tris, "<u4").ravel()
    accessors = [
        {"bufferView": view(pos.tobytes()), "componentType": 5126, "count": len(pos), "type": "VEC3"},
        {"bufferView": view(uv.tobytes()), "componentType": 5126, "count": len(uv), "type": "VEC2"},
        {"bufferView": view(tris.tobytes()), "componentType": 5125, "count": len(tris), "type": "SCALAR"},
    ]
    doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
           "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2,
                                       "material": 0}]}],
           "materials": [{"doubleSided": double_sided,
                          "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, 1]}}]}
    if texture is not None:
        png = io.BytesIO()
        Image.fromarray(texture).save(png, "PNG")
        doc["images"] = [{"bufferView": view(png.getvalue()), "mimeType": "image/png"}]
        doc["textures"] = [{"source": 0}]
        doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"] = {"index": 0}
    blob = b"".join(chunks)
    doc.update(accessors=accessors, bufferViews=views, buffers=[{"byteLength": len(blob)}])
    text = json.dumps(doc).encode()
    text += b" " * (-len(text) % 4)
    body = struct.pack("<I4s", len(text), b"JSON") + text + struct.pack("<I4s", len(blob), b"BIN\x00") + blob
    path.write_bytes(struct.pack("<4sII", b"glTF", 2, 12 + len(body)) + body)


def grid_faces(cols: int, rows: int) -> list[tuple[int, int, int]]:
    faces = []
    for r in range(rows):
        for c in range(cols):
            a = r * (cols + 1) + c
            faces += [(a, a + 1, a + cols + 1), (a + cols + 1, a + 1, a + cols + 2)]
    return faces


def painted_grid(n: int, keep_every: int):
    """Flat two-colour cloth with unequal UV scale above and below the waist.

    keep_every=2 drops every other row and column. Surviving vertices keep their exact UV, but the
    colour boundary moves when the waist row is dropped. Returns mesh, texture, boundary shift.
    """
    lines = sorted(set(range(0, n + 1, keep_every)) | {n})
    coords = np.array(lines) / n
    pos = [(x, y, 0.0) for y in coords for x in coords]
    uv = [(x, 0.5 + (y - 0.5) * (0.9 if y < 0.5 else 0.3)) for y in coords for x in coords]
    texture = np.zeros((64, 64, 3), np.uint8)
    texture[:32], texture[32:] = (28, 54, 83), (219, 52, 48)
    v = np.array([0.5 + (y - 0.5) * (0.9 if y < 0.5 else 0.3) for y in coords])
    shift = abs(float(np.interp(0.5, v, coords)) - 0.5)       # fraction of model height
    size = len(lines) - 1
    return pos, uv, grid_faces(size, size), texture, shift


def sphere(segments: int, rings: int, hole: bool = False):
    pos, uv = [], []
    for r in range(rings + 1):
        t = np.pi * r / rings
        for s in range(segments + 1):
            p = 2 * np.pi * s / segments
            pos.append((np.sin(t) * np.cos(p), np.cos(t), np.sin(t) * np.sin(p)))
            uv.append((s / segments, r / rings))
    faces = grid_faces(segments, rings)
    if hole:   # remove a patch facing +Z (seen by the first view)
        keep = []
        for f in faces:
            centre = np.mean([pos[i] for i in f], axis=0)
            if not (centre[2] > 0.9 and abs(centre[1]) < 0.35):
                keep.append(f)
        faces = keep
    checker = np.full((256, 256, 3), 190, np.uint8)
    return pos, uv, faces, checker


def measure(directory: Path) -> dict:
    """Builds every test mesh and returns the measured rows."""
    rows: dict = {"painted_grid": [], "sphere": []}
    for n in (6, 10, 14, 18, 26, 34, 50, 16):     # n/2 odd drops the waist row; 16 is the control
        pos, uv, faces, tex, _ = painted_grid(n, 1)
        write_glb(directory / "src.glb", pos, uv, faces, tex, double_sided=True)
        pos2, uv2, faces2, tex2, shift = painted_grid(n, 2)
        write_glb(directory / "lod.glb", pos2, uv2, faces2, tex2, double_sided=True)
        result = lod_qa.compare(lod_qa.load(directory / "src.glb"), lod_qa.load(directory / "lod.glb"))
        rows["painted_grid"].append({"n": n, "triangles": [len(faces), len(faces2)],
                                     "shift_pct": round(100 * shift, 3), **result})
    pos, uv, faces, tex = sphere(64, 32)
    write_glb(directory / "src.glb", pos, uv, faces, tex)
    source = lod_qa.load(directory / "src.glb")
    rows["source_cost"] = lod_qa.cost(source)
    for label, args in [("32x16", (32, 16)), ("16x8", (16, 8)), ("8x4", (8, 4)), ("6x3", (6, 3)),
                        ("64x32_hole", (64, 32, True))]:
        pos, uv, faces, tex = sphere(*args)
        write_glb(directory / "lod.glb", pos, uv, faces, tex)
        model = lod_qa.load(directory / "lod.glb")
        rows["sphere"].append({"lod": label, "triangles": len(faces), **lod_qa.compare(source, model)})
    return rows


class LodQaTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as d:
            cls.rows = measure(Path(d))

    def test_identical_model_is_clean(self):
        with tempfile.TemporaryDirectory() as d:
            pos, uv, faces, tex = sphere(16, 8)
            write_glb(Path(d) / "a.glb", pos, uv, faces, tex)
            model = lod_qa.load(Path(d) / "a.glb")
        self.assertEqual(lod_qa.compare(model, model),
                         {"silhouette_diff": 0.0, "colour_patch_pixels": 0, "flags": []})

    def test_silhouette_flags_coarse_sphere_and_hole(self):
        by = {r["lod"]: r for r in self.rows["sphere"]}
        self.assertNotIn("silhouette", by["32x16"]["flags"])
        self.assertIn("silhouette", by["6x3"]["flags"])
        self.assertIn("silhouette", by["64x32_hole"]["flags"])     # back faces are culled

    def test_large_boundary_shift_is_flagged(self):
        big = [r for r in self.rows["painted_grid"] if r["shift_pct"] >= 5]
        self.assertTrue(big)
        self.assertTrue(all("colour" in r["flags"] for r in big))

    def test_texture_estimate(self):
        self.assertEqual(lod_qa.mip_bytes(4096, 4096), 89478484)   # 85.3 MiB, as upstream states


if __name__ == "__main__":
    if "--report" in sys.argv:
        with tempfile.TemporaryDirectory() as d:
            print(json.dumps(measure(Path(d)), indent=1))
    else:
        unittest.main()
