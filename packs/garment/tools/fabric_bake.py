"""pack:garment — procedural PBR fabric for a .garment.json (own work, output CC0; numpy + Pillow only).

Two scales, as the engine's material has them:
  - weave tile (detail_albedo / detail_normal): cotton jersey knit or 3/1 denim twill, true size in mm;
  - garment atlas (albedo / normal / metallic_roughness with occlusion in R): seams, hems, topstitch, wear,
    fine creases that the 2.5 cm cloth mesh cannot fold.

  python packs/garment/tools/fabric_bake.py --garment out/pants.garment.json --fabric denim --out-dir out
"""
from __future__ import annotations

import argparse
import json
import os
from collections import Counter

import numpy as np
from PIL import Image

FABRICS = {
    # linear-ish sRGB base, thread colour, roughness, metres per weave tile, crease height (mm)
    "denim": {"base": (0.17, 0.235, 0.36), "thread": (0.72, 0.50, 0.24), "rough": 0.86, "tile_m": 0.032, "crease_mm": 0.5},
    "jersey": {"base": (0.80, 0.785, 0.75), "thread": (0.76, 0.745, 0.71), "rough": 0.93, "tile_m": 0.032, "crease_mm": 0.35},
}


def noise(shape, cells, rng):
    """Periodic value noise in [-1, 1], `cells` = (rows, cols) lattice cells."""
    g = rng.uniform(-1, 1, cells)
    y = np.arange(shape[0]) * cells[0] / shape[0]
    x = np.arange(shape[1]) * cells[1] / shape[1]
    iy, ix = y.astype(int), x.astype(int)
    fy, fx = y - iy, x - ix
    fy, fx = (fy * fy * (3 - 2 * fy))[:, None], (fx * fx * (3 - 2 * fx))[None]
    a = g[iy % cells[0]][:, ix % cells[1]]
    b = g[iy % cells[0]][:, (ix + 1) % cells[1]]
    c = g[(iy + 1) % cells[0]][:, ix % cells[1]]
    d = g[(iy + 1) % cells[0]][:, (ix + 1) % cells[1]]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def normal_map(h, texel):
    """Height (same unit as texel) -> glTF normal map (green up: +Y against the image rows)."""
    dx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / (2 * texel)
    dy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / (2 * texel)
    n = np.stack([-dx, dy, np.ones_like(h)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n * 0.5 + 0.5


def save(path, img, quality=92):
    Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8)).save(path, quality=quality, subsampling=0)


def weave_tile(fabric, tile_m, rng, n=512):
    """(albedo multiplier, normal) of a seamless weave tile."""
    u = (np.arange(n) + 0.5) / n
    x, y = np.meshgrid(u, u)
    mm = tile_m * 1000 / n
    if fabric == "denim":  # 3/1 right-hand twill: indigo warp over three wefts, white weft under
        ends = 48
        cx, cy = np.floor(x * ends).astype(int), np.floor(y * ends).astype(int)
        fx, fy = x * ends - cx - 0.5, y * ends - cy - 0.5
        weft = (cx + cy) % 4 == 0
        along = ((y * ends + cx) % 4) / 4  # position along the warp float
        warp_h = np.sqrt(np.clip(1 - (2.0 * fx) ** 2, 0, 1)) * (0.35 + 0.65 * np.sin(np.pi * along))
        weft_h = np.sqrt(np.clip(1 - (2.0 * fy) ** 2, 0, 1)) * 0.45
        h = np.where(weft, weft_h, warp_h) * 0.22
        slub = 1 + 0.10 * rng.uniform(-1, 1, ends)[cx] + 0.08 * noise((n, n), (6, ends), rng)
        warp_c = np.stack([0.80 * slub, 0.82 * slub, 0.86 * slub], -1)
        weft_c = np.array([1.0, 1.0, 1.0]) * (1 + 0.06 * rng.uniform(-1, 1, ends))[cy][..., None]
        albedo = np.where(weft[..., None], weft_c, warp_c) * (0.72 + 0.28 * np.clip(h / 0.2, 0, 1))[..., None]
    else:  # plain jersey: columns of V shaped stitches
        wales, courses = 32, 40
        cx = np.floor(x * wales)
        fx = x * wales - cx - 0.5
        side = np.abs(fx)
        fy = (y * courses + 1.1 * side) % 1.0 - 0.5
        leg = np.exp(-((side - 0.24) / 0.17) ** 2)
        h = leg * np.sqrt(np.clip(1 - (1.75 * fy) ** 2, 0, 1)) * 0.20
        fuzz = 0.03 * noise((n, n), (128, 128), rng) + 0.03 * noise((n, n), (24, 24), rng)
        albedo = np.repeat((0.80 + 0.20 * np.clip(h / 0.18, 0, 1) + fuzz)[..., None], 3, -1)
    return np.clip(albedo, 0, 1), normal_map(h, mm)


def cut_free(mesh):
    """Vertices on seams that only GarmentCode's half panels need: a T-shirt has no seam down the middle of
    the chest and back, nor along the top of the sleeve."""
    panel = {i: r["name"] for r in mesh["panels"] for i in range(r["first_vertex"], r["first_vertex"] + r["vertex_count"])}
    y = np.array(mesh["positions"])[:, 1]
    axis = {r["name"]: y[r["first_vertex"]: r["first_vertex"] + r["vertex_count"]].mean() for r in mesh["panels"]}
    out = set()
    for i, j in mesh["seams"]:
        a, b = sorted((panel[i], panel[j]))
        middle = "torso" in a and a.replace("left", "right") == b
        top = "sleeve" in a and "sleeve" in b and a[:-1] == b[:-1] and y[i] > axis[a]
        if middle or top:
            out |= {i, j}
    return out


def boundary(mesh):
    """Per panel boundary segments: (a, b, arc start in m, kind) with kind 0 seam, 1 free edge."""
    uses = Counter(frozenset((q[k], q[(k + 1) % 4])) for q in mesh["quads"] for k in range(4))
    sewn = {i for p in mesh["seams"] for i in p}
    flat = np.array(mesh["pattern_uv"])
    plain = cut_free(mesh)
    nxt = {q[k]: q[(k + 1) % 4] for q in mesh["quads"] for k in range(4) if uses[frozenset((q[k], q[(k + 1) % 4]))] == 1}
    out, seen = [], set()
    for start in list(nxt):
        v, arc = start, 0.0
        while v in nxt and v not in seen:
            seen.add(v)
            w = nxt[v]
            if not (v in plain and w in plain):
                out.append((v, w, arc, 0 if v in sewn and w in sewn else 1))
            arc += float(np.linalg.norm(flat[w] - flat[v]))
            v = w
    return out


def edge_fields(mesh, size, m_per_uv, reach_m=0.03):
    """Distance (m) to the nearest seam / free edge within `reach_m`, arc length along it, and coverage."""
    uv = np.array(mesh["uvs"]) * size
    texel = m_per_uv / size
    dist = np.full((2, size, size), 1.0, np.float32)
    arc = np.zeros((2, size, size), np.float32)
    r = reach_m / texel
    box = np.zeros((len(uv), 4))  # an edge only marks its own panel, not the neighbour across the atlas margin
    for q in mesh["panels"]:
        s = slice(q["first_vertex"], q["first_vertex"] + q["vertex_count"])
        box[s] = [*(uv[s].min(0) - 0.0045 / texel), *(uv[s].max(0) + 0.0045 / texel)]
    for a, b, s0, kind in boundary(mesh):
        p, q = uv[a], uv[b]
        lo = np.maximum(np.floor(np.maximum(np.minimum(p, q) - r, box[a, :2])), 0).astype(int)
        hi = np.minimum(np.ceil(np.minimum(np.maximum(p, q) + r, box[a, 2:])) + 1, size).astype(int)
        x, y = np.meshgrid(np.arange(lo[0], hi[0]) + 0.5, np.arange(lo[1], hi[1]) + 0.5)
        d = q - p
        t = np.clip(((x - p[0]) * d[0] + (y - p[1]) * d[1]) / max(d @ d, 1e-9), 0, 1)
        dd = np.hypot(x - p[0] - t * d[0], y - p[1] - t * d[1]) * texel
        win = (slice(lo[1], hi[1]), slice(lo[0], hi[0]))
        near = dd < dist[kind][win]
        dist[kind][win][near] = dd[near]
        arc[kind][win][near] = (s0 + t * np.linalg.norm(d) * texel)[near]
    return dist, arc, texel


def stitch(dist, arc, offset, texel, pitch=0.0032, width=0.0007):
    """Topstitch thread at `offset` from an edge: 0..1 mask (also its height)."""
    w = max(width, texel * 0.75)
    line = np.clip(1.4 - np.abs(dist - offset) / w, 0, 1)
    dash = np.clip(3.0 * (np.cos(2 * np.pi * arc / pitch) + 0.55), 0, 1)
    return line * dash


def creases(size, texel, rng):
    """Fine directionless wrinkles (ridged noise, 0..1)."""
    out = np.zeros((size, size))
    for wave_m, gain in ((0.030, 0.6), (0.014, 0.4)):
        cells = max(4, int(size * texel / wave_m))
        n = noise((size, size), (cells, cells), rng) + 0.5 * noise((size, size), (cells // 2 + 1, cells * 2), rng)
        out += gain * (1 - np.abs(np.clip(n, -1, 1))) ** 3
    return out


def panel_mask(mesh, size, test):
    """Texels of the panels whose name passes `test` (their atlas boxes)."""
    uv = np.array(mesh["uvs"]) * size
    m = np.zeros((size, size), bool)
    for r in mesh["panels"]:
        if test(r["name"]):
            p = uv[r["first_vertex"]: r["first_vertex"] + r["vertex_count"]]
            lo, hi = np.floor(p.min(0)).astype(int) - 4, np.ceil(p.max(0)).astype(int) + 4
            m[max(lo[1], 0):hi[1], max(lo[0], 0):hi[0]] = True
    return m


def bake(mesh, fabric, size, seed=7, color=None):
    f = FABRICS[fabric]
    rng = np.random.default_rng(seed)
    uv, flat = np.array(mesh["uvs"]), np.array(mesh["pattern_uv"])
    r = mesh["panels"][0]
    s = slice(r["first_vertex"], r["first_vertex"] + r["vertex_count"])
    m_per_uv = float(np.ptp(flat[s], 0).max() / np.ptp(uv[s], 0).max())
    dist, arc, texel = edge_fields(mesh, size, m_per_uv)
    seam, free = dist
    base = np.array(color or f["base"])
    band = panel_mask(mesh, size, lambda n: n.startswith("wb"))
    broad = noise((size, size), (9, 9), rng) * 0.6 + noise((size, size), (37, 37), rng) * 0.4
    crease = creases(size, texel, rng)
    height = crease * f["crease_mm"] * 1e-3
    tone = 1 + (0.05 if fabric == "denim" else 0.02) * broad
    # Turned hem: a second layer of cloth up to the topstitch, a soft step where it ends.
    hem_w = 0.012 if fabric == "denim" else 0.020
    hem = 1 / (1 + np.exp(np.clip((free - hem_w - 0.001) / 0.0006, -50, 50)))
    height += 0.0006 * hem
    roll = np.exp(-((seam / 0.0022) ** 2))        # the seam line sinks, its allowance bulges next to it
    bulge = np.exp(-(((seam - 0.005) / 0.003) ** 2))
    height += (0.0006 * bulge - 0.0010 * roll) * (1.0 if fabric == "denim" else 0.5)
    ao = 1 - (0.35 if fabric == "denim" else 0.18) * roll - 0.10 * hem * np.exp(-((free - hem_w) / 0.002) ** 2)
    thread = np.zeros((size, size))
    if fabric == "denim":
        for o in (0.0025, 0.0085):
            thread = np.maximum(thread, stitch(seam, arc[0], o, texel) * ~band)
        thread = np.maximum(thread, stitch(seam, arc[0], 0.003, texel) * band)
        thread = np.maximum(thread, stitch(free, arc[1], np.where(band, 0.004, hem_w), texel))
        # Wear: raised cloth (seam bulges, hem ridge, crease tops) loses its indigo first.
        wear = np.clip(0.55 * bulge + 0.45 * np.exp(-((free / 0.002) ** 2)) + 0.30 * (crease - 0.45) + 0.16 * broad, -0.2, 1)
        # Broad fading down the front of the thighs.
        for q in mesh["panels"]:
            if q["name"].startswith("pant_f"):
                p = uv[q["first_vertex"]: q["first_vertex"] + q["vertex_count"]] * size
                lo, hi = p.min(0), p.max(0)
                y, x = np.mgrid[int(lo[1]):int(hi[1]), int(lo[0]):int(hi[0])]
                cx, cy = (x - lo[0]) / (hi[0] - lo[0]) - 0.5, (y - lo[1]) / (hi[1] - lo[1])
                wear[int(lo[1]):int(hi[1]), int(lo[0]):int(hi[0])] += 0.30 * np.exp(-(cx / 0.17) ** 2 - ((cy - 0.62) / 0.24) ** 2)
        faded = np.array([0.50, 0.58, 0.68])
        albedo = base * tone[..., None] + (faded - base) * np.clip(wear, -0.2, 1)[..., None] * 0.62
    else:
        for o in (hem_w - 0.001, hem_w - 0.006):
            thread = np.maximum(thread, 0.8 * stitch(free, arc[1], o, texel))
        # Ribbed neckline and hem: ribs across the turned edge of the bodice.
        rib = panel_mask(mesh, size, lambda n: "torso" in n) & (free < hem_w)
        height += 0.0002 * rib * np.cos(2 * np.pi * arc[1] / 0.004) * (free < hem_w - 0.002)
        albedo = base * tone[..., None] * (1 - 0.05 * (1 - crease))[..., None]
    height += 0.0004 * thread
    albedo = albedo * (1 - thread[..., None]) + np.array(f["thread"]) * thread[..., None]
    albedo *= (1 - (0.30 if fabric == "denim" else 0.10) * roll)[..., None]
    rough = np.clip(f["rough"] + 0.03 * broad - 0.12 * thread, 0.05, 1)
    return {"albedo": albedo, "normal": normal_map(height, texel),
            "orm": np.stack([ao, rough, np.zeros_like(ao)], -1), "m_per_uv": m_per_uv}


def main(argv=None):
    ap = argparse.ArgumentParser(description="pack:garment fabric (procedural, CC0 output)")
    ap.add_argument("--garment", required=True)
    ap.add_argument("--fabric", required=True, choices=sorted(FABRICS))
    ap.add_argument("--color", help="r,g,b base colour (sRGB 0..1)")
    ap.add_argument("--size", type=int, default=2048)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--out-dir", required=True)
    a = ap.parse_args(argv)
    with open(a.garment, encoding="utf-8") as f:
        mesh = json.load(f)
    name = os.path.basename(a.garment).removesuffix(".garment.json")
    os.makedirs(a.out_dir, exist_ok=True)
    fab = FABRICS[a.fabric]
    albedo, normal = weave_tile(a.fabric, fab["tile_m"], np.random.default_rng(a.seed))
    save(os.path.join(a.out_dir, f"{a.fabric}_weave_albedo.jpg"), albedo)
    save(os.path.join(a.out_dir, f"{a.fabric}_weave_normal.jpg"), normal)
    maps = bake(mesh, a.fabric, a.size, a.seed, tuple(map(float, a.color.split(","))) if a.color else None)
    for k in ("albedo", "normal", "orm"):
        save(os.path.join(a.out_dir, f"{name}_{k}.jpg"), maps[k], 88 if k != "normal" else 92)
    tiling = maps["m_per_uv"] / fab["tile_m"]
    tex = lambda p, srgb: {"path": p, "color_space": "srgb" if srgb else "linear"}
    material = {
        "$schema": "../../../schemas/yun.mat.schema.json", "version": "1.0", "shader": "pbr_deferred", "double_sided": True,
        "scalars": {"metallic": 0.0, "roughness": 1.0, "detail_strength": 1.0},
        "vectors": {"base_color": [1.0, 1.0, 1.0, 1.0], "detail_tiling": [round(tiling, 3), round(tiling, 3)]},
        "textures": {"albedo": tex(f"{name}_albedo.jpg", True), "normal": tex(f"{name}_normal.jpg", False),
                     "metallic_roughness": tex(f"{name}_orm.jpg", False), "occlusion": tex(f"{name}_orm.jpg", False),
                     "detail_albedo": tex(f"{a.fabric}_weave_albedo.jpg", True),
                     "detail_normal": tex(f"{a.fabric}_weave_normal.jpg", False)}}
    with open(os.path.join(a.out_dir, f"{name}.yun.mat.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(material, f, indent=2)
        f.write("\n")
    print(json.dumps({"garment": name, "fabric": a.fabric, "mm_per_texel": round(maps["m_per_uv"] / a.size * 1000, 2)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
