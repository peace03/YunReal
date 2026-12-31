"""Builds a portrait package (.yrnb) from GPU inputs recorded in a headless run of the MIT web demo.

usage: python pack_data.py <capture folder> <original src folder> <out file> [--new-person <look.json>]      (needs numpy, zstandard)
The capture holds the exact buffers and textures the page uploads for one person: its default one or, with the
tables of tools/portrait_extract, a new one. No portrait, photo or image file is read here. --new-person also writes the
settings of the skin map generator, which the engine otherwise takes from the 58-year-old, and leaves out what the shaders
draw after his portraits. yhuman.py turns the package into the files the engine reads. Container: b"YRNB0001", u32 header size, JSON header, zstd blobs.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

import numpy as np

import cage
from capture import Capture
from yrnb import Package

CAP, SRC, OUT = Capture(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
EYE = 13248  # indices of the two eyeballs behind those of the skin
package = Package()
put = package.put
res, data, find = CAP.res, CAP.data, CAP.find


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
    corners = find("kose", "ucgen")
    gold = CAP.first(corners, np.uint32)
    patch_at = max(u[0] for u in CAP.uploads[corners])  # the eyelid patch is written behind skin and eyeballs
    gold, eyes = gold[:patch_at // 4 - EYE].reshape(-1, 3), gold[patch_at // 4 - EYE:patch_at // 4].reshape(-1, 3)
    key = lambda t: (t[:, 0].astype(np.int64) << 40) + (t[:, 1].astype(np.int64) << 20) + t[:, 2]  # noqa: E731
    shown = np.isin(key(tris), key(gold))
    assert np.array_equal(tris[shown], gold)
    pos = res(find("gövde", "bas"), np.float32).reshape(-1, 3)[:len(welded)].astype(np.float64)[first]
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
    ten = res(find("ten", "ten"), np.float32).reshape(-1, 8)[:len(welded)][first]
    lo, hi = ten.min(0), ten.max(0)
    put("skin_zone_range", np.stack([lo, hi]).astype(np.float32))
    put("skin_zones", np.round((ten - lo) / np.maximum(hi - lo, 1e-9) * 65535).astype(np.uint16), "delta")
    nv, eye0 = len(welded), 172575  # the original keeps 6720 shirt vertices between skin and eyes
    prox = next(d for d in (data(int(f.stem), np.uint32) for f in sorted((CAP.dir / "data").glob("*.bin"), key=lambda p: int(p.stem)) if 600000 < f.stat().st_size < 1200000 and f.stat().st_size % 12 == 0)
                if np.array_equal(d[-EYE:], eyes.ravel()))[:-EYE].reshape(-1, 3)
    put("proxy_triangles", prox[(prox < nv).all(1)], "delta")
    put("eye_ball_positions", res(find("yerles", "konumG"), np.float32).reshape(-1, 3))
    put("eye_ball_triangles", (eyes - eye0).astype(np.uint16), "delta")
    # Eyelid patch: coarse triangle numbers move from the clothed list to the full list.
    full = np.nonzero(shown)[0]
    n = max(u[0] for u in CAP.uploads[find("kose", "uvler")]) // 8
    k = res(find("yama", "yamaK"), np.uint32).reshape(-1, 4).copy()
    k[:, 0] = full[k[:, 0]]
    put("lid_patch_vertices", k, "delta")
    put("lid_patch_coarse", res(find("yamaKaba", "yamaV"), np.uint32).reshape(-1, 4), "delta")
    d = res(find("yama", "yamaD"), np.uint32).reshape(-1, 2).copy()
    d[:, 0] = full[d[:, 0]]
    put("lid_patch_nodes", d, "delta")
    bits = np.unpackbits(res(find("ucgen", "yamaS"), np.uint32).view(np.uint8), bitorder="little")[:len(gold)].astype(bool)
    hide = np.zeros(len(tris), bool)
    hide[full[bits]] = True
    put("lid_patch_covers", np.packbits(hide, bitorder="little"))
    raw = CAP.first(corners, np.uint32, patch_at).reshape(-1, 3) - n
    put("lid_patch_triangles", raw.astype(np.uint32), "delta")


def assembled(tex, layer, size):
    """Texture layer put together from its recorded uploads (before anything is rendered into it)."""
    out = np.zeros((size, size, 4), np.uint8)
    for mip, origin, k, (w, h) in CAP.uploads[tex]:
        if mip == 0 and origin[2] == layer:
            out[origin[1]:origin[1] + h, origin[0]:origin[0] + w] = data(k, np.uint8).reshape(h, w, 4)
    return out


def textures():
    put("skin_fields", CAP.slices(find("harita", "P"), np.uint16), "paeth", 3)
    put("skin_colour_fields", CAP.slices(find("harita", "B"), np.uint16), "paeth", 3)
    put("learned_grids", CAP.slices(find("harita", "OG", size=[96, 96, 4]), np.uint16), "paeth")
    colours = find("deri", "dRenk")
    put("param_layers", np.stack([assembled(colours, k, 2048) for k in (1, 2)]), "paeth")
    put("iris_colour", res(find("goz", "gzIrisRenk"), np.uint8).reshape(2, 512, 2048, 4), "paeth", 1)
    put("iris_height", res(find("goz", "gzIrisYuk"), np.uint16).reshape(2, 512, 2048, 1), "paeth", 3)
    put("sclera_veins", res(find("goz", "gzDamar"), np.uint8).reshape(2, 2048, 2048, 1), "paeth")
    put("sclera_detail", res(find("goz", "gzDamar2"), np.uint8).reshape(2, 512, 512, 4), "paeth")
    put("iris_caustic", res(find("goz", "gzKostik"), np.uint16).reshape(16, 64, 64, 4), "paeth")
    put("lash_occlusion", np.stack([res(find("goz", "gzKirpik", i), np.uint8).reshape(128, 1024, 2) for i in (0, 1)]), "paeth")
    put("ltc_table", res(find("deri", "ltcT"), np.uint16).reshape(1, 16, 16, 4))
    put("hair_shadow", res(find("deri", "kilH"), np.uint8).reshape(2, 1024, 1024, 4), "paeth")
    put("face_state", res(find("deri", "yuzH"), np.uint16).reshape(2, 512, 512, 4), "paeth", 2)
    put("blood_flow", res(find("yerles", "kanH", 0, [512, 512]), np.uint16).reshape(1, 512, 512, 4), "paeth", 2)


def tables():
    for name, var, c in (("crease_grid", "pk", 2), ("crease_list", "pi", 1), ("crease_parts", "pl", 4), ("spot_grid", "ik", 2), ("spot_list", "ii", 1), ("spot_strokes", "il", 4)):
        put(name, CAP.first(find("harita", var, 0), np.uint32).reshape(-1, c))
    for number, name in enumerate(("dictionary_strokes", "groove_strokes")):
        put(name, CAP.first(find("harita", "sz", number), np.uint32).reshape(-1, 8))
    for number, name in enumerate(("relief_atoms", None, "ear_relief_atoms", "colour_atoms", "ear_colour_atoms")):  # the second is another state of the ear
        if name:
            put(name, CAP.first(find("harita", "at", number), np.uint32).reshape(-1, 8))
    put("ear_map", CAP.first(find("harita", "CI"), np.uint32).reshape(-1, 4))
    put("skin_constants", CAP.first(find("deri", "sabitT"), np.uint32).reshape(-1, 4))
    # Start values of the skin node buffer: hair follicles, cell tile numbers, dome table (skin place and zone values).
    nodes = find("deri", "dDug")
    put("follicles", CAP.first(nodes, np.uint32).reshape(-1, 1))
    put("cell_tiles", CAP.first(nodes, np.uint32, 16777216).reshape(-1, 1))
    put("dome_table", CAP.first(nodes, np.uint32, 16793600).reshape(-1, 8))
    put("skin_settings", res(find("deri", "dA"), np.uint32).reshape(-1, 4))
    put("eye_left", res(find("kapak paket", "gyL"), np.uint32).reshape(-1, 4))
    put("eye_right", res(find("kapak paket", "gyR"), np.uint32).reshape(-1, 4))
    for number, name in enumerate(("eye_left_frame", "eye_right_frame")):
        put(name, res(find("gozHazir", "gzEk", number, 48), np.uint32).reshape(-1, 4))
    put("head_pose", res(find("deri", "durus"), np.uint32).reshape(-1, 4))
    for name, var, c in (("eye_mesh_positions", "agP", 3), ("eye_mesh_normals", "agN", 3), ("eye_mesh_params", "agE", 4)):
        put(name, res(find("kapak ag", var), np.float32).reshape(-1, c))
    put("eye_mesh_indices", data(CAP.files(350736)[0], np.uint32).reshape(-1, 3), "delta")


def person():
    """struct PersonSettings of portrait_package.hpp."""
    u = next(CAP.data(k, np.uint32) for i, v in sorted(CAP.uses.items()) if ("harita", "u") in v and CAP.size(i) == 96 for _, k in CAP.uploads[i])
    code = next(q[2]["code"] for q in CAP.objects.values() if q[1] == "module" and q[2].get("label") == "harita")
    fold = float(re.search(r"const KATM = ([\d.]+);", code)[1])
    look = json.loads(Path(sys.argv[sys.argv.index("--new-person") + 1]).read_text(encoding="utf-8"))  # {"ear_glow", "neckline" (32 heights)}
    own = np.array([0, fold, look["ear_glow"], 1, *look["neckline"], *np.ravel(look["lid_fold"]), *look["lid_line"], *look["nostril"], *look["lid_tone"], *look["eye"]], np.float32)
    put("person_settings", np.concatenate([[u[2], 0, 0, 0], u[4:12], u[16:24], own.view(np.uint32)]).astype(np.uint32).reshape(-1, 4))


mesh()
textures()
tables()
if "--new-person" in sys.argv:
    person()
package.write(OUT)
