"""Builds assets/third_party/nobody/adam58.yrnb from GPU inputs recorded in a headless run of the MIT web demo.

usage: python pack_data.py <capture folder> <original src folder> <out file>      (needs numpy, zstandard)
The capture holds the exact buffers and textures the original uploads for its default person (age 58); no portrait, photo or
image file is involved. Container: b"YRNB0001", u32 header size, JSON header, zstd blobs. See portrait_package.cpp.
"""
from __future__ import annotations

import json
import struct
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
import zstandard

import cage

CAP, SRC, OUT = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
LOG = json.loads((CAP / "log.json").read_text(encoding="utf-8"))
entries, blobs = [], []
POOL = ThreadPoolExecutor(6)


def res(i, t):
    return np.fromfile(CAP / f"res/{i}_0.bin", t)


def data(i, t):
    return np.fromfile(CAP / f"data/{i}.bin", t)


def zigzag(d, bits):
    d = ((d + (1 << (bits - 1))) % (1 << bits)) - (1 << (bits - 1))
    return ((d << 1) ^ (d >> 63)) & ((1 << bits) - 1)


def put(name, a, filt="none", shift=0):
    """filters: none/delta over (N, C); paeth over (L, H, W, C). `shift` drops low bits (rounded)."""
    a = np.ascontiguousarray(a)
    kind = {"uint8": "u8", "uint16": "u16", "int16": "u16", "uint32": "u32", "float32": "f32", "float16": "u16"}[a.dtype.name]
    bits = a.dtype.itemsize * 8
    u = a.view(f"u{bits // 8}").astype(np.int64)
    shape = list(a.shape)
    if shift:
        u = np.minimum((u + (1 << (shift - 1))) >> shift, (1 << (bits - shift)) - 1)
    if filt == "paeth":
        p = np.zeros_like(u)
        left, up, ul = u[:, 1:, :-1], u[:, :-1, 1:], u[:, :-1, :-1]
        hi, lo = np.maximum(left, up), np.minimum(left, up)
        p[:, 1:, 1:] = np.where(ul >= hi, lo, np.where(ul <= lo, hi, left + up - ul))
        u = np.moveaxis(zigzag(u - p, bits), -1, 0)
    else:
        u = u.reshape(len(u), -1)
        if filt == "delta":
            u = zigzag(np.diff(u, axis=0, prepend=0), bits)
        u = u.T
    raw = b"".join(((u >> (8 * k)) & 255).astype(np.uint8).tobytes() for k in range(bits // 8))
    entries.append({"name": name, "type": kind, "shape": shape, "filter": filt, "shift": shift})
    blobs.append(POOL.submit(lambda: zstandard.ZstdCompressor(level=19).compress(raw)))


def mesh():
    q, names, ids, part, sharp = cage.build_cage()
    uq, orig = cage.cut_cage(q, ids, part)
    W, U = cage.levels(len(names), q, sharp), cage.levels(len(orig), uq, {})
    faces = U[-1].fine_q
    welded = np.zeros(U[-1].fine_n, int)
    welded[faces.reshape(-1)] = W[-1].fine_q.reshape(-1)
    first = np.full(W[-1].fine_n, -1)
    first[welded[::-1]] = np.arange(len(welded))[::-1]
    diag = cage.diagonals(SRC, len(faces))
    tris = cage.triangles(faces, diag)
    gold = res(556, np.uint32)[:945771].reshape(-1, 3)
    key = lambda t: (t[:, 0].astype(np.int64) << 40) + (t[:, 1].astype(np.int64) << 20) + t[:, 2]  # noqa: E731
    shown = np.isin(key(tris), key(gold))
    assert np.array_equal(tris[shown], gold)
    pos = res(1955, np.float32).reshape(-1, 3)[:len(welded)].astype(np.float64)[first]
    n0 = len(names)

    def cc(x):
        for level in W:
            x = level.carry(x)
        return x
    ctrl = pos[:n0].copy()
    for _ in range(60):
        ctrl += pos[:n0] - cc(ctrl)[:n0]
    ctrl = ctrl.astype(np.float32)
    disp = pos - cc(ctrl.astype(np.float64))
    scale = np.abs(disp).max() / 32767
    put("cage_quads", q.astype(np.uint16))
    put("cage_uv_quads", uq.astype(np.uint16))
    put("cage_positions", ctrl)
    put("cage_uvs", np.frombuffer(cage.source_string(SRC / "kafes/tablo.ts", "U"), np.uint16).reshape(-1, 2))
    put("cage_creases", np.array([(a, b, round(s * 100)) for (a, b), s in sharp.items()], np.uint16))
    put("quad_diagonals", np.packbits(diag, bitorder="little"))
    put("displacement", np.round(disp / scale).astype(np.int16), "delta")
    put("displacement_scale", np.array([[scale]], np.float32))
    put("clothing_hidden", np.packbits(~shown, bitorder="little"))
    ten = res(561, np.float32).reshape(-1, 8)[:len(welded)][first]
    lo, hi = ten.min(0), ten.max(0)
    put("skin_zone_range", np.stack([lo, hi]).astype(np.float32))
    put("skin_zones", np.round((ten - lo) / np.maximum(hi - lo, 1e-9) * 65535).astype(np.uint16), "delta")
    nv, eye0 = len(welded), 172575  # the original keeps 6720 shirt vertices between skin and eyes
    prox = data(137, np.uint32)[:-13248].reshape(-1, 3)
    put("proxy_triangles", prox[(prox < nv).all(1)], "delta")
    put("eye_ball_positions", res(545, np.float32).reshape(-1, 3))
    put("eye_ball_triangles", (res(556, np.uint32)[945771:959019].reshape(-1, 3) - eye0).astype(np.uint16), "delta")
    # Eyelid patch: coarse triangle numbers move from the clothed list to the full list.
    full = np.nonzero(shown)[0]
    n, m, kb, nt = res(552, np.uint32)[:4]
    k = res(2621, np.uint32).reshape(-1, 4)[:m].copy()
    k[:, 0] = full[k[:, 0]]
    put("lid_patch_vertices", k, "delta")
    put("lid_patch_coarse", res(2622, np.uint32).reshape(-1, 4)[:kb], "delta")
    d = res(2623, np.uint32).reshape(-1, 2).copy()
    d[:, 0] = full[d[:, 0]]
    put("lid_patch_nodes", d, "delta")
    bits = np.unpackbits(res(553, np.uint32).view(np.uint8), bitorder="little")[:nt].astype(bool)
    hide = np.zeros(len(tris), bool)
    hide[full[bits]] = True
    put("lid_patch_covers", np.packbits(hide, bitorder="little"))
    raw = data(580, np.uint32).reshape(-1, 3) - n
    put("lid_patch_triangles", raw.astype(np.uint32), "delta")


def assembled(tex, layer, size):
    """Texture layer put together from its recorded uploads (before anything is rendered into it)."""
    out = np.zeros((size, size, 4), np.uint8)
    for x in LOG:
        if x[0] == "wt" and x[1] == tex and x[2] == 0 and x[3][2] == layer:
            (ox, oy, _), (w, h) = x[3], x[6][:2]
            out[oy:oy + h, ox:ox + w] = data(x[4], np.uint8).reshape(h, w, 4)
    return out


def textures():
    def grid(ids, layers):
        parts = [data(i, np.uint16).reshape(layers, -1, 512, 4) for i in ids]
        return np.concatenate(parts, 1)
    put("skin_fields", grid((199, 200, 201), 8), "paeth", 3)
    put("skin_colour_fields", grid((202, 203, 204), 5), "paeth", 3)
    put("learned_grids", data(377, np.uint16).reshape(4, 96, 96, 4), "paeth")
    put("param_layers", np.stack([assembled(1147, k, 2048) for k in (1, 2)]), "paeth")
    put("iris_colour", res(353, np.uint8).reshape(2, 512, 2048, 4), "paeth", 1)
    put("iris_height", res(354, np.uint16).reshape(2, 512, 2048, 1), "paeth", 3)
    put("sclera_veins", res(355, np.uint8).reshape(2, 2048, 2048, 1), "paeth")
    put("sclera_detail", res(356, np.uint8).reshape(2, 512, 512, 4), "paeth")
    put("iris_caustic", res(357, np.uint16).reshape(16, 64, 64, 4), "paeth")
    put("lash_occlusion", np.stack([res(i, np.uint8).reshape(128, 1024, 2) for i in (676, 685)]), "paeth")
    put("ltc_table", res(566, np.uint16).reshape(1, 16, 16, 4))
    put("hair_shadow", res(4760, np.uint8).reshape(2, 1024, 1024, 4), "paeth")
    put("face_state", res(4768, np.uint16).reshape(2, 512, 512, 4), "paeth", 2)
    put("blood_flow", res(2145, np.uint16).reshape(1, 512, 512, 4), "paeth", 2)


def tables():
    for name, i, c in (("crease_grid", 702, 2), ("crease_list", 703, 1), ("crease_parts", 704, 4), ("spot_grid", 705, 2),
                       ("spot_list", 706, 1), ("spot_strokes", 707, 4), ("dictionary_strokes", 1480, 8),
                       ("groove_strokes", 1495, 8), ("relief_atoms", 1502, 8), ("ear_relief_atoms", 1518, 8),
                       ("colour_atoms", 1781, 8), ("ear_colour_atoms", 1796, 8), ("ear_map", 1517, 4), ("skin_constants", 16, 4)):
        put(name, res(i, np.uint32).reshape(-1, c))
    # Start values of the skin node buffer: hair follicles, cell tile numbers, dome table (skin place and zone values).
    put("follicles", data(214, np.uint32).reshape(-1, 1))
    put("cell_tiles", data(211, np.uint32).reshape(-1, 1))
    put("dome_table", data(212, np.uint32).reshape(-1, 8))
    put("skin_settings", res(1908, np.uint32).reshape(-1, 4))
    for name, i in (("eye_left", 675), ("eye_right", 684), ("eye_left_frame", 693), ("eye_right_frame", 695)):
        put(name, res(i, np.uint32).reshape(-1, 4))
    put("head_pose", np.fromfile(CAP / "views/front_560.bin", np.uint32).reshape(-1, 4))
    for name, i, t, c in (("eye_mesh_positions", 319, np.float32, 3), ("eye_mesh_normals", 320, np.float32, 3),
                          ("eye_mesh_params", 321, np.float32, 4)):
        put(name, res(i, t).reshape(-1, c))
    put("eye_mesh_indices", data(13, np.uint32).reshape(-1, 3), "delta")


mesh()
textures()
tables()
blobs = [b.result() for b in blobs]
for i, entry in enumerate(entries):
    entry |= {"offset": sum(map(len, blobs[:i])), "bytes": len(blobs[i])}
    print(f"{entry['name']:24s} {entry['type']} {entry['shape']} {entry['filter']} -> {entry['bytes']}")
head = json.dumps({"entries": entries}, separators=(",", ":")).encode()
OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(b"YRNB0001" + struct.pack("<I", len(head)) + head + b"".join(blobs))
print("total", OUT.stat().st_size)
