# Path C asset processing: Poly Haven glTF (in _dl/) -> engine-ready GLBs in meshes/ and RGBA
# foliage textures in assets/. Deterministic. Run after fetch_assets.py:
#   python -P tools/process_assets.py
# What it fixes for the engine (see LOG_C.md "막힌 곳"):
#  - foliage twig meshes are millions of triangles: keep a seeded fraction of twig cards, scale kept
#    cards up about their centre to hold canopy coverage (classic leaf-card reduction)
#  - KHR_texture_transform is ignored by the loader: baked into TEXCOORD_0
#  - no TANGENT -> loader uses a UV-agnostic orthogonal tangent: UV-gradient tangents written here
#  - COLOR_0 is read as wind weights by foliage: Poly Haven's AO colours replaced by wind weights
#  - BLEND foliage + jpg diffuse without alpha: diffuse + separate alpha map -> RGBA png, alphaMode MASK
import json
import math
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gltf_io import Gltf, compute_tangents, write_glb  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(ROOT, "_dl")
MESH = os.path.join(ROOT, "meshes")
ASSET = os.path.join(ROOT, "assets")
for d in (MESH, ASSET):
    os.makedirs(d, exist_ok=True)


def rel_from_mesh(path):
    return os.path.relpath(path, MESH).replace("\\", "/")


def rgba_from(diff, alpha, out, max_size=2048):
    if os.path.exists(out):
        return out
    c = Image.open(diff).convert("RGB")
    a = Image.open(alpha).convert("L").resize(c.size)
    im = Image.merge("RGBA", (*c.split(), a))
    if im.width > max_size:
        im = im.resize((max_size, max_size), Image.LANCZOS)
    im.save(out)
    return out


def tex_transform(info):
    ext = (info or {}).get("extensions", {}).get("KHR_texture_transform")
    if not ext:
        return None
    return np.array(ext.get("scale", [1, 1]), np.float32), np.array(ext.get("offset", [0, 0]), np.float32)


def islands(idx, nv):
    """Connected triangle islands (shared vertices) by label propagation: label per triangle."""
    tri = idx.reshape(-1, 3).astype(np.int64)
    lab = np.arange(nv, dtype=np.int64)
    for _ in range(500):
        m = np.minimum(np.minimum(lab[tri[:, 0]], lab[tri[:, 1]]), lab[tri[:, 2]])
        new = lab.copy()
        for k in range(3):
            np.minimum.at(new, tri[:, k], m)
        new = new[new]
        if np.array_equal(new, lab):
            break
        lab = new
    return lab[tri[:, 0]]


def thin_cards(pos, idx, keep, seed, grow):
    """Keep a seeded fraction of triangle islands; scale kept islands by `grow` about their centroid.
    Returns (pos, idx, island id per vertex) compacted."""
    tl = islands(idx, len(pos))
    uniq, inv = np.unique(tl, return_inverse=True)
    rng = np.random.default_rng(seed)
    keep_island = rng.random(len(uniq)) < keep
    tri = idx.reshape(-1, 3)[keep_island[inv]]
    inv_k = inv[keep_island[inv]]
    used = np.unique(tri)
    remap = np.full(len(pos), -1, np.int64)
    remap[used] = np.arange(len(used))
    vert_island = np.zeros(len(pos), np.int64)
    vert_island[tri[:, 0]] = inv_k
    vert_island[tri[:, 1]] = inv_k
    vert_island[tri[:, 2]] = inv_k
    p = pos[used].astype(np.float64)
    vi = vert_island[used]
    cnt = np.bincount(vi, minlength=len(uniq)).astype(np.float64)
    cen = np.stack([np.bincount(vi, p[:, k], minlength=len(uniq)) for k in range(3)], 1) / np.maximum(cnt, 1)[:, None]
    p = cen[vi] + (p - cen[vi]) * grow
    return p.astype(np.float32), remap[tri].reshape(-1).astype(np.uint32), used, vi


def cluster_decimate(pos, nrm, uv, idx, cell):
    """Vertex clustering (cell in metres): merge vertices per grid cell, drop collapsed triangles.
    Crude, for distant LODs of solid trunk/branch scans only."""
    key = np.floor(pos / cell).astype(np.int64)
    _, rep, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    inv = inv.reshape(-1)
    cnt = np.bincount(inv).astype(np.float32)[:, None]
    p = np.stack([np.bincount(inv, pos[:, k]) for k in range(3)], 1).astype(np.float32) / cnt
    n = np.stack([np.bincount(inv, nrm[:, k]) for k in range(3)], 1).astype(np.float32)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-8)
    t = inv[idx.reshape(-1, 3)]
    t = t[(t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])]
    return p, n, uv[rep], t.reshape(-1).astype(np.uint32)


def pack_colors(r, g, b, a):
    return (np.clip(np.stack([r, g, b, a], 1), 0, 1) * 255 + 0.5).astype(np.uint8)


def convert(src, mesh_indices, out, mat_spec, twig_keep=None, recentre=True, wind="tree", seed=1, lod1=False):
    """mat_spec: {source material name: (out name, dict(alpha=path|None, factor=[...], rough=..))}."""
    g = Gltf(src)
    images, img_index = [], {}

    def image(path):
        r = rel_from_mesh(path)
        if r not in img_index:
            img_index[r] = len(images)
            images.append(r)
        return img_index[r]

    def src_image(tex_info):
        t = g.j["textures"][tex_info["index"]]
        return os.path.join(g.dir, g.j["images"][t["source"]]["uri"])

    out_mats, mat_out_index, prims = [], {}, []
    for mi in mesh_indices:
        for p in g.j["meshes"][mi]["primitives"]:
            sm = g.j["materials"][p["material"]]
            if sm["name"] not in mat_spec:
                continue
            if lod1 and mat_spec[sm["name"]][1].get("lod0_only"):
                continue
            oname, opt = mat_spec[sm["name"]]
            d = g.primitive(p)
            pos, nrm, idx = d["pos"], d["nrm"], d["idx"]
            if d["uv"] is None:  # e.g. fir_tree_01 trunk_c has no TEXCOORD_0: cylindrical projection
                uv = np.stack([np.arctan2(pos[:, 2], pos[:, 0]) / (2 * np.pi) * 2.0, pos[:, 1] / 2.0], 1)
            else:
                uv = d["uv"].copy()
            if d["uv"] is None and opt.get("uvless_material"):
                # the UV-less scan gets a cylindrical projection: use a tileable source material for it
                sm = next(m for m in g.j["materials"] if m["name"] == opt["uvless_material"])
            pbr = sm["pbrMetallicRoughness"]
            tt = tex_transform(pbr.get("baseColorTexture")) if d["uv"] is not None else None
            if tt is not None:
                uv = uv * tt[0] + tt[1]
            island_v = None
            if opt.get("cards") and twig_keep is not None and twig_keep < 1.0:
                grow = opt.get("grow", min(twig_keep ** -0.5, 3.0))
                pos, idx, used, island_v = thin_cards(pos, idx, twig_keep, seed, grow)
                nrm, uv = nrm[used], uv[used]
            if opt.get("decimate") and lod1:
                pos, nrm, uv, idx = cluster_decimate(pos, nrm, uv, idx, opt["decimate"])
            if oname not in mat_out_index:
                mat_out_index[oname] = len(out_mats)
                diff = src_image(pbr["baseColorTexture"])
                if opt.get("alpha"):
                    diff = rgba_from(diff, opt["alpha"], os.path.join(ASSET, f"{oname}_rgba.png"))
                m = {"name": oname, "doubleSided": True,
                     "pbrMetallicRoughness": {"baseColorTexture": {"index": image(diff)}, "metallicFactor": 0.0,
                                              "baseColorFactor": opt.get("factor", [1, 1, 1, 1])}}
                if "metallicRoughnessTexture" in pbr:
                    m["pbrMetallicRoughness"]["metallicRoughnessTexture"] = {"index": image(src_image(pbr["metallicRoughnessTexture"]))}
                if "normalTexture" in sm:
                    m["normalTexture"] = {"index": image(src_image(sm["normalTexture"]))}
                if opt.get("alpha"):
                    m["alphaMode"] = "MASK"
                    m["alphaCutoff"] = opt.get("cutoff", 0.5)
                out_mats.append(m)
            prims.append({"pos": pos, "nrm": nrm, "uv": uv, "idx": idx, "material": mat_out_index[oname],
                          "kind": opt.get("kind", "solid"), "island": island_v})
    # recentre on the XZ of the trunk base (lowest 5 % of vertices), ground at y = 0
    allp = np.concatenate([p["pos"] for p in prims])
    if recentre:
        y0 = allp[:, 1].min()
        low = allp[allp[:, 1] < y0 + 0.05 * (allp[:, 1].max() - y0)]
        off = np.array([low[:, 0].mean(), y0, low[:, 2].mean()], np.float32)
    else:
        off = np.zeros(3, np.float32)
    rng = np.random.default_rng(seed + 100)
    height = allp[:, 1].max() - allp[:, 1].min()
    for p in prims:
        p["pos"] = p["pos"] - off
        p["nrm"] = p["nrm"] / np.maximum(np.linalg.norm(p["nrm"], axis=1, keepdims=True), 1e-8)
        p["tan"] = compute_tangents(p["pos"], p["nrm"], p["uv"], p["idx"])
        x, y, z = p["pos"][:, 0], p["pos"][:, 1], p["pos"][:, 2]
        radial = np.hypot(x, z)
        n = len(x)
        if wind == "tree":
            if p["kind"] == "trunk":
                p["col"] = pack_colors(np.zeros(n), np.zeros(n), np.zeros(n), np.ones(n))
            else:
                phase = rng.random(p["island"].max() + 1)[p["island"]] if p["island"] is not None else (radial * 0.37) % 1.0
                leafy = p["kind"] == "twig"
                p["col"] = pack_colors(np.clip(radial / 4.0, 0, 1) * (1.0 if leafy else 0.6),
                                       np.full(n, 0.7 if leafy else 0.0), phase, np.full(n, 0.3 if leafy else 1.0))
        else:  # low plant: flutter grows with height
            p["col"] = pack_colors(np.clip(y / max(height, 0.1), 0, 1), np.full(n, 0.5), (x * 1.7 + z * 2.3) % 1.0,
                                   np.full(n, 0.3))
    write_glb(out, prims, out_mats, images)
    tris = sum(len(p["idx"]) // 3 for p in prims)
    return {"out": os.path.basename(out), "tris": int(tris), "height_m": float(height)}


def fir(variant_mesh, name, keep, seed):
    src = os.path.join(DL, "fir_tree_01", "fir_tree_01_2k.gltf")
    alpha = os.path.join(DL, "fir_tree_01", "textures", "fir_tree_01_twig_alpha_2k.png")
    spec = {"fir_tree_01_twig": ("twig", {"alpha": alpha, "cards": True, "kind": "twig", "cutoff": 0.45}),
            "fir_tree_01_bark": ("branch", {"kind": "branch", "decimate": 0.03}),
            "fir_tree_01_dead_branches": ("branch_dead", {"kind": "branch", "lod0_only": True})}
    for t in ("a", "b", "c"):
        spec[f"fir_tree_01_trunk_{t}"] = ("trunk", {"kind": "trunk", "decimate": 0.07,
                                                    "uvless_material": "fir_tree_01_bark"})
    return convert(src, [variant_mesh], os.path.join(MESH, f"{name}.glb"), spec, twig_keep=keep, seed=seed,
                   lod1=name.endswith("_lod1"))


def low_plant(asset, res, meshes, name, seed, alpha_key="alpha"):
    src = os.path.join(DL, asset, f"{asset}_{res}.gltf")
    alpha = os.path.join(DL, asset, "textures", f"{asset}_{alpha_key}_{res}.png")
    g = Gltf(src)
    spec = {m["name"]: (m["name"], {"alpha": alpha, "kind": "leaf", "cutoff": 0.4}) for m in g.j["materials"]}
    return convert(src, meshes, os.path.join(MESH, f"{name}.glb"), spec, wind="plant", seed=seed)


def solid_prop(asset, res, meshes, name):
    src = os.path.join(DL, asset, f"{asset}_{res}.gltf")
    g = Gltf(src)
    spec = {m["name"]: (m["name"], {"kind": "trunk"}) for m in g.j["materials"]}
    return convert(src, meshes, os.path.join(MESH, f"{name}.glb"), spec, wind="tree")


if __name__ == "__main__":
    from build_cabin import build_cabin  # noqa: E402

    report = []
    # LOD0 ~150-250k triangles each, LOD1 ~40-60k (twig cards thinned harder, scaled more)
    report.append(fir(2, "fir_c", 0.45, 11))
    report.append(fir(2, "fir_c_lod1", 0.08, 12))
    report.append(fir(1, "fir_b", 0.09, 21))
    report.append(fir(1, "fir_b_lod1", 0.016, 22))
    report.append(fir(0, "fir_a", 0.05, 31))
    report.append(fir(0, "fir_a_lod1", 0.008, 32))
    for i in range(4):
        report.append(low_plant("fern_02", "2k", [i], f"fern_{i}", 40 + i))
    report.append(low_plant("shrub_04", "2k", [0], "shrub", 50))
    g = Gltf(os.path.join(DL, "rock_moss_set_01", "rock_moss_set_01_1k.gltf"))
    for i in range(len(g.j["meshes"])):
        report.append(solid_prop("rock_moss_set_01", "1k", [i], f"rock_{i}"))
    report.append(solid_prop("tree_stump_01", "1k", list(range(len(Gltf(os.path.join(DL, "tree_stump_01", "tree_stump_01_1k.gltf")).j["meshes"]))), "stump"))
    report.append(build_cabin(MESH, DL))
    with open(os.path.join(ASSET, "process_report.json"), "w", encoding="utf-8") as fh:
        json.dump(report, fh, indent=1)
    for r in report:
        print(r)
