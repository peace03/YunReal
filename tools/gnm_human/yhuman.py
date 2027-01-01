"""Splits portrait packages (.yrnb) into the shared pool of the engine and one identity file per person (.yhuman).

usage: python yhuman.py pool <any person.yrnb> <neutral head.yrnb> <out.yhpool>
       python yhuman.py person <data.yrnb> <hair.yrnb or -> <pool.yhpool> <out.yhuman> --name <text> --age <years>
                                [--maps exact|compact] [--source <text>]
       python yhuman.py list <file>

Both files share one container: 8 bytes of magic (b"YHPL0001" pool, b"YHUM0001" person), u32 header size, JSON header, zstd
blobs. The blobs are copied from the .yrnb as they are; only the control cage changes, from positions to offsets from the
pool's neutral cage. The pool holds what every person shares: the head's topology and texture layout, the neutral cage, the
fields and tile list the 3D skin cells grow from, and two optics tables. Nothing in it was measured on a person: the neutral
package comes from the untouched template of the base mesh. `pool` in a person's header names the topology it needs.
--maps compact (default) lets the renderer keep compressed skin maps and use the pool's cells; exact keeps the person's own
cells and full maps (the 58-year-old of the original, whose picture must not change).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path

import numpy as np
import zstandard

import yrnb

POOL_MAGIC, HUMAN_MAGIC = b"YHPL0001", b"YHUM0001"
TOPOLOGY = ("cage_quads", "cage_uv_quads", "cage_uvs", "cage_creases", "quad_diagonals", "proxy_triangles", "eye_ball_triangles",
            "eye_mesh_indices")
OPTICS = ("ltc_table", "iris_caustic")
CELL_FIELDS = 5  # layers of skin_fields the cell generator reads: grain, size and pores, folds, hair roots, texture metric
SECTIONS = {
    "shape": ("control_offset", "displacement", "displacement_scale", "skin_zone_range", "skin_zones", "eye_ball_positions",
              "lid_patch_vertices", "lid_patch_coarse", "lid_patch_nodes", "lid_patch_covers", "lid_patch_triangles", "dome_table",
              "head_pose"),
    "skin": ("skin_fields", "skin_colour_fields", "learned_grids", "param_layers", "skin_constants", "hair_shadow", "face_state",
             "blood_flow", "follicles", "cell_tiles"),
    "strokes": ("crease_grid", "crease_list", "crease_parts", "spot_grid", "spot_list", "spot_strokes", "dictionary_strokes",
                "groove_strokes", "relief_atoms", "ear_relief_atoms", "colour_atoms", "ear_colour_atoms", "ear_map"),
    "eyes": ("iris_colour", "iris_height", "sclera_veins", "sclera_detail", "lash_occlusion", "eye_left", "eye_right",
             "eye_left_frame", "eye_right_frame", "eye_mesh_positions", "eye_mesh_normals", "eye_mesh_params"),
    "settings": ("skin_settings", "person_settings"),
}
OWN_CELLS = ("follicles", "cell_tiles")  # only in files with exact maps
UNUSED = ("clothing_hidden",)  # the engine draws the whole head


class Container:
    """Entries and compressed blobs of any of the three files."""

    def __init__(self, path: Path) -> None:
        self.file = Path(path).read_bytes()
        size = struct.unpack("<I", self.file[8:12])[0]
        self.head = json.loads(self.file[12:12 + size])
        self.base = 12 + size
        self.entries = {e["name"]: e for e in self.head["entries"]}

    def blob(self, name: str) -> bytes:
        e = self.entries[name]
        return self.file[self.base + e["offset"]:self.base + e["offset"] + e["bytes"]]


class Writer:
    def __init__(self) -> None:
        self.entries, self.blobs = [], []

    def copy(self, source: Container, name: str, section: str, new_name: str | None = None) -> None:
        self.entries.append(source.entries[name] | {"name": new_name or name, "section": section})
        self.blobs.append(source.blob(name))

    def put(self, name: str, a: np.ndarray, section: str, filt: str = "none") -> None:
        package = yrnb.Package()
        package.put(name, a, filt)
        self.entries.append(package.entries[0] | {"section": section})
        self.blobs.append(package.blobs[0].result())

    def write(self, out: Path, magic: bytes, head: dict) -> None:
        at = 0
        for e, blob in zip(self.entries, self.blobs):
            e |= {"offset": at, "bytes": len(blob)}
            at += len(blob)
        text = json.dumps(head | {"entries": self.entries}, separators=(",", ":"), ensure_ascii=False).encode()
        out.write_bytes(magic + struct.pack("<I", len(text)) + text + b"".join(self.blobs))
        print(f"{out.name}: {out.stat().st_size / 1e6:.2f} MB, {len(self.entries)} entries, pool {head['pool']}")


def pool_id(source: Container) -> str:
    """Names a topology: files with the same id can share a pool."""
    h = hashlib.sha256()
    for name in TOPOLOGY:
        h.update(zstandard.ZstdDecompressor().decompress(source.blob(name)))
    return h.hexdigest()[:16]


def write_pool(person: Path, neutral: Path, out: Path) -> None:
    a, n, values, w = Container(person), Container(neutral), yrnb.read(neutral), Writer()
    assert pool_id(a) == pool_id(n), "different topology"
    for name in TOPOLOGY:
        w.copy(n, name, "topology")
    for name in OPTICS:
        assert np.array_equal(yrnb.read(person)[name], values[name]), name  # really the same for everybody
        w.copy(n, name, "optics")
    w.put("base_cage", values["cage_positions"], "topology")
    w.put("cell_fields", values["skin_fields"][:CELL_FIELDS], "cells", "paeth")
    w.copy(n, "cell_tiles", "cells")
    w.write(out, POOL_MAGIC, {"version": 1, "pool": pool_id(n)})


def offsets(position: np.ndarray, base: np.ndarray) -> np.ndarray:
    """32-bit offsets that give the position back bit by bit when added to the base in 32 bits."""
    offset = position - base
    for _ in range(8):
        wrong = base + offset != position
        if not wrong.any():
            return offset
        offset = np.where(wrong, np.nextafter(offset, np.where(base + offset < position, np.inf, -np.inf).astype(np.float32)), offset)
    worst = np.abs(base + offset - position).max()
    print(f"control offsets: {int((base + offset != position).sum())} values differ by up to {worst * 1e6:.4f} um")
    return offset


def write_person(a: argparse.Namespace) -> None:
    data, pool, w = Container(a.data), Container(a.pool), Writer()
    assert pool_id(data) == pool.head["pool"], "this person needs another pool"
    base, cage = yrnb.read(a.pool)["base_cage"], yrnb.read(a.data)["cage_positions"]
    known = set(TOPOLOGY + OPTICS + UNUSED + ("cage_positions",))
    for section, names in SECTIONS.items():
        for name in names:
            known.add(name)
            if name == "control_offset":
                w.put(name, offsets(cage, base), section)
            elif name in data.entries and not (a.maps == "compact" and name in OWN_CELLS):
                w.copy(data, name, section)
            elif name not in OWN_CELLS and name != "person_settings":
                raise KeyError(name)
    assert known >= set(data.entries), set(data.entries) - known
    if a.hair != "-":
        hair = Container(a.hair)
        for name in hair.entries:
            w.copy(hair, name, "hair")
    w.write(a.out, HUMAN_MAGIC, {"version": 1, "pool": pool.head["pool"], "maps": a.maps,
                                 "person": {"name": a.name, "age": a.age, "source": a.source}})


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    s = sub.add_parser("pool")
    for name in ("person", "neutral", "out"):
        s.add_argument(name, type=Path)
    s = sub.add_parser("person")
    for name, kind in (("data", Path), ("hair", str), ("pool", Path), ("out", Path)):
        s.add_argument(name, type=kind)
    s.add_argument("--name", required=True)
    s.add_argument("--age", type=float, required=True)
    s.add_argument("--maps", choices=("exact", "compact"), default="compact")
    s.add_argument("--source", default="")
    s = sub.add_parser("list")
    s.add_argument("file", type=Path)
    a = p.parse_args()
    if a.what == "pool":
        write_pool(a.person, a.neutral, a.out)
    elif a.what == "person":
        write_person(a)
    else:
        c = Container(a.file)
        print({k: v for k, v in c.head.items() if k != "entries"})
        for e in c.head["entries"]:
            print(f"{e.get('section', ''):9} {e['name']:22} {e['type']} {str(e['shape']):24} {e['bytes']:9}")


if __name__ == "__main__":
    main()
