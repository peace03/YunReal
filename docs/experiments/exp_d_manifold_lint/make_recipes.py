#!/usr/bin/env python3
"""Writes the three experiment D prop recipes (clean-room JSON operation trees) into recipes/.

Deterministic (fixed seeds, standard library only). Usage from the repository root:
    python docs/experiments/exp_d_manifold_lint/make_recipes.py
"""
import json
import math
import random
from pathlib import Path

OUT = Path(__file__).resolve().parent / "recipes"


def r(v):
    return round(v, 5)


def box(size, center=True):
    node = {"op": "box", "size": [r(s) for s in size]}
    if not center:
        node["center"] = False
    return node


def translate(offset, *children):
    return {"op": "translate", "offset": [r(o) for o in offset], "children": list(children)}


def rotate(degrees, *children):
    return {"op": "rotate", "degrees": [r(d) for d in degrees], "children": list(children)}


def op(name, *children):
    return {"op": name, "children": list(children)}


def cylinder(radius, height, segments=None, top=None):
    node = {"op": "cylinder", "radius": r(radius), "height": r(height)}
    if segments:
        node["segments"] = segments
    if top is not None:
        node["radius_top"] = r(top)
    return node


def ring(outer, inner, height, segments):
    return op("difference", cylinder(outer, height, segments), cylinder(inner, height + 0.02, segments))


def part(name, material, shape):
    return {"name": name, "material": material, "shape": shape}


# ---------------------------------------------------------------------------------------------
# 1. Jeju jeongnang gate + basalt stone wall (dry-stacked rounded stones clipped flat at the ends)
# ---------------------------------------------------------------------------------------------
def stone_wall(rng, x0, x1, height=1.0, thickness=0.5):
    stones = []
    course_h = 0.25
    y = 0.0
    course = 0
    while y < height - 0.05:
        x = x0 - 0.2 - (0.18 if course % 2 else 0.0)
        while x < x1 + 0.2:
            w = rng.uniform(0.38, 0.52)
            h = rng.uniform(course_h + 0.04, course_h + 0.09)
            d = rng.uniform(thickness - 0.02, thickness + 0.06)
            rounded = op("intersection", box([w, h, d]),
                         {"op": "sphere", "radius": r(0.5 * math.sqrt(w * w + h * h + d * d) * 0.86),
                          "segments": 20})
            tilt = [rng.uniform(-6, 6), rng.uniform(-8, 8), rng.uniform(-6, 6)]
            stones.append(translate([x + w * 0.5, y + h * 0.5, rng.uniform(-0.02, 0.02)],
                                    rotate(tilt, rounded)))
            x += w - 0.05
        y += course_h
        course += 1
    clip = translate([(x0 + x1) * 0.5, 0.75, 0.0], box([x1 - x0, 1.5, 1.0]))
    return op("intersection", op("union", *stones), clip)


def jeju_recipe():
    rng = random.Random(1102)
    gate_half = 0.8      # inner faces of the stone posts
    post_w = 0.3
    post_h = 1.3
    hole_r = 0.055
    bar_r = 0.045
    holes = [0.45, 0.75, 1.05]
    seg = 24
    along_x = [0, 0, 90]  # cylinder axis +Y -> X

    parts = [
        part("wall_left", "basalt", stone_wall(rng, -gate_half - post_w - 2.0, -gate_half - post_w)),
        part("wall_right", "basalt", stone_wall(rng, gate_half + post_w, gate_half + post_w + 2.0)),
    ]
    for side, sign in (("left", -1), ("right", 1)):
        cx = sign * (gate_half + post_w * 0.5)
        cuts = [translate([cx, y, 0], rotate(along_x, cylinder(hole_r, post_w + 0.1, seg))) for y in holes]
        post = op("difference", translate([cx, post_h * 0.5, 0], box([post_w, post_h, post_w])), *cuts)
        parts.append(part(f"jeongjuseok_{side}", "basalt_post", post))
    # Bars rest on the bottom of each hole, seated 0.5 mm deep (below the 1 mm penetration limit).
    seat = hole_r - bar_r + 0.0005
    for i, y in enumerate(holes):
        length = 2.0 * (gate_half + 0.15)
        parts.append(part(f"jeongnang_{i}", "pine",
                          translate([0, y - seat, 0], rotate(along_x, cylinder(bar_r, length, seg)))))
    return {
        "version": 1, "units": "m", "segments": 24, "hard_angle_deg": 40, "uv_scale": 0.75,
        "materials": {
            "basalt": {"base_color": [0.17, 0.17, 0.18, 1], "roughness": 0.95},
            "basalt_post": {"base_color": [0.22, 0.21, 0.21, 1], "roughness": 0.9},
            "pine": {"base_color": [0.46, 0.33, 0.2, 1], "roughness": 0.75},
        },
        "lint": {"min_thickness": 0.004},
        "parts": parts,
    }


# ---------------------------------------------------------------------------------------------
# 2. Indoor table + bench (two grounded assemblies side by side)
# ---------------------------------------------------------------------------------------------
def table_bench_recipe():
    parts = []
    top_y0, top_t = 0.70, 0.05
    leg, lx, lz = 0.07, 0.72, 0.32
    chamfer = op("intersection", box([1.6, top_t, 0.8]),
                 rotate([45, 0, 0], box([1.7, 0.8 / math.sqrt(2) + 0.02, 0.8 / math.sqrt(2) + 0.02])))
    parts.append(part("table_top", "oak", translate([0, top_y0 + top_t * 0.5, 0], chamfer)))
    for i, (sx, sz) in enumerate(((-1, -1), (-1, 1), (1, -1), (1, 1))):
        tapered = cylinder(leg * 0.5 * math.sqrt(2), top_y0, 4, top=leg * 0.62 * math.sqrt(2))
        shape = translate([sx * lx, top_y0 * 0.5, sz * lz], rotate([0, 45, 0], tapered))
        parts.append(part(f"table_leg_{i}", "oak", shape))
    rail_h, rail_t = 0.08, 0.025
    # Rails span between the legs' top faces (legs are 0.0868 m square at the top).
    top_half = leg * 0.62
    for i, sz in enumerate((-1, 1)):
        length = 2 * (lx - top_half)
        parts.append(part(f"apron_x_{i}", "oak",
                          translate([0, top_y0 - rail_h * 0.5, sz * lz], box([length, rail_h, rail_t]))))
    for i, sx in enumerate((-1, 1)):
        length = 2 * (lz - top_half)
        parts.append(part(f"apron_z_{i}", "oak",
                          translate([sx * lx, top_y0 - rail_h * 0.5, 0], box([rail_t, rail_h, length]))))

    bz = 0.75
    seat_y0, seat_t = 0.40, 0.05
    parts.append(part("bench_seat", "walnut", translate([0, seat_y0 + seat_t * 0.5, bz], box([1.4, seat_t, 0.35]))))
    for i, sx in enumerate((-1, 1)):
        slab = translate([sx * 0.55, seat_y0 * 0.5, bz], box([0.05, seat_y0, 0.30]))
        arch = translate([sx * 0.55, 0, bz], rotate([0, 0, 90], cylinder(0.08, 0.1, 32)))
        parts.append(part(f"bench_leg_{i}", "walnut", op("difference", slab, arch)))
    parts.append(part("bench_stretcher", "walnut", translate([0, 0.13, bz], box([1.05, 0.06, 0.04]))))
    return {
        "version": 1, "units": "m", "segments": 32, "hard_angle_deg": 35, "uv_scale": 0.5,
        "materials": {
            "oak": {"base_color": [0.56, 0.4, 0.24, 1], "roughness": 0.6},
            "walnut": {"base_color": [0.33, 0.21, 0.13, 1], "roughness": 0.55},
        },
        "lint": {"min_thickness": 0.004},
        "parts": parts,
    }


# ---------------------------------------------------------------------------------------------
# 3. Coastal lighthouse lantern room (tower stub, gallery, railing, glazing, lens, roof)
# ---------------------------------------------------------------------------------------------
def lighthouse_recipe():
    seg = 48
    parts = [
        part("tower", "white_paint", translate([0, 0.5, 0], cylinder(0.9, 1.0, seg))),
        part("gallery_deck", "iron", translate([0, 1.06, 0], cylinder(1.2, 0.12, seg))),
    ]
    post_r, ring_r, post_h = 0.025, 1.12, 0.9
    for i in range(8):
        a = 2 * math.pi * i / 8
        parts.append(part(f"rail_post_{i}", "iron",
                          translate([ring_r * math.cos(a), 1.12 + post_h * 0.5, ring_r * math.sin(a)],
                                    cylinder(post_r, post_h, 16))))
    parts.append(part("top_rail", "iron", translate([0, 2.02 + 0.025, 0], ring(1.145, 1.095, 0.05, seg))))
    parts.append(part("parapet", "white_paint", translate([0, 1.32, 0], cylinder(0.8, 0.4, seg))))
    mullions = []
    for i in range(6):
        a = 360.0 * i / 6
        rad = math.radians(a)
        # 2 cm into each ring so the union fuses them (faces that only touch stay separate solids).
        mullions.append(translate([0.78 * math.cos(rad), 2.12, 0.78 * math.sin(rad)],
                                  rotate([0, -a, 0], box([0.04, 1.14, 0.04]))))
    frame = op("union",
               translate([0, 1.545, 0], ring(0.8, 0.7, 0.05, seg)),
               translate([0, 2.695, 0], ring(0.8, 0.7, 0.05, seg)),
               *mullions)
    parts.append(part("lantern_frame", "iron", frame))
    parts.append(part("glazing", "glass", translate([0, 2.12, 0], ring(0.74, 0.72, 1.1, seg))))
    parts.append(part("lens_pedestal", "iron", translate([0, 1.72, 0], cylinder(0.08, 0.4, 24))))
    parts.append(part("lens", "lens", translate([0, 1.92 + 0.175, 0], cylinder(0.2, 0.35, 32))))
    parts.append(part("roof", "red_paint", translate([0, 2.72 + 0.275, 0], cylinder(0.9, 0.55, seg, top=0.08))))
    parts.append(part("vent_stem", "iron", translate([0, 3.27 + 0.06, 0], cylinder(0.06, 0.12, 24))))
    parts.append(part("vent_ball", "red_paint", translate([0, 3.39 + 0.1, 0], {"op": "sphere", "radius": 0.1, "segments": 24})))
    return {
        "version": 1, "units": "m", "segments": 32, "hard_angle_deg": 35, "uv_scale": 1.0,
        "materials": {
            "white_paint": {"base_color": [0.88, 0.88, 0.85, 1], "roughness": 0.5},
            "red_paint": {"base_color": [0.62, 0.08, 0.06, 1], "roughness": 0.45},
            "iron": {"base_color": [0.08, 0.08, 0.09, 1], "metallic": 1, "roughness": 0.45},
            "glass": {"base_color": [0.55, 0.7, 0.75, 1], "roughness": 0.08},
            "lens": {"base_color": [1.0, 0.92, 0.6, 1], "roughness": 0.2, "emissive": [4.0, 3.4, 1.8]},
        },
        "lint": {"min_thickness": 0.004},
        "parts": parts,
    }


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, recipe in (("jeju_jeongnang_wall.json", jeju_recipe()),
                         ("table_bench.json", table_bench_recipe()),
                         ("lighthouse_lantern.json", lighthouse_recipe())):
        (OUT / name).write_text(json.dumps(recipe, indent=1) + "\n", encoding="utf-8")
        print(name, len(recipe["parts"]), "parts")


if __name__ == "__main__":
    main()
