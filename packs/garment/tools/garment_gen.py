"""pack:garment — parametric sewing pattern -> quad garment mesh for a YunReal character.

GarmentCode's pattern programs (MIT) build the 2D pattern from design parameters and body
measurements; quad_mesh.py turns it into quads, UVs and seam pairs placed around the body.
GarmentCode's own meshing / simulation stack (CGAL: GPL, CairoSVG: LGPL, its NVIDIA Warp fork) is
neither installed nor imported.

  <pack>/env/Scripts/python.exe packs/garment/tools/garment_gen.py --character <char>.glb \
      --design tshirt_skirt [--set sleeve.length.v=0.6] --out out/tee.garment.json
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
import types
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import garment_grade  # noqa: E402
import quad_mesh  # noqa: E402
import numpy as np  # noqa: E402
from body_measure import measure, read_character  # noqa: E402

TEE = {"meta.upper.v": "Shirt", "sleeve.sleeveless.v": False, "sleeve.length.v": 0.45, "sleeve.end_width.v": 0.95, "sleeve.sleeve_angle.v": 40,
       "shirt.width.v": 1.12, "shirt.length.v": 1.6, "sleeve.connecting_width.v": 0.35, "collar.width.v": 0.1, "collar.fc_depth.v": 0.4}
PRESETS = {
    "tshirt": TEE,
    "tshirt_skirt": {**TEE, "shirt.length.v": 1.25, "meta.bottom.v": "SkirtCircle", "meta.wb.v": "FittedWB", "waistband.width.v": 0.15},
    "skirt": {"meta.bottom.v": "PencilSkirt", "meta.wb.v": "FittedWB", "waistband.width.v": 0.15, "pencil-skirt.flare.v": 1.25},
    "pants": {"meta.bottom.v": "Pants", "meta.wb.v": "FittedWB", "waistband.width.v": 0.15, "pants.length.v": 0.86, "pants.width.v": 1.05, "pants.flare.v": 0.7},
}
# Wearing ease (cm) added to the measured body: a pattern cut to the skin can only stretch when it moves.
BOTTOM_EASE = {"waist": 2.0, "waist_back_width": 1.0, "hips": 3.0, "hip_back_width": 1.8, "leg_circ": 1.5, "crotch_hip_diff": 2.5}
EASE = {"tshirt": {"shoulder_w": 4.0}, "tshirt_skirt": {"shoulder_w": 4.0, **BOTTOM_EASE, "waist": 6.0, "waist_back_width": 2.0}, "skirt": BOTTOM_EASE, "pants": BOTTOM_EASE}


def default_src():
    root = os.environ.get("YR_MODEL_CACHE") or os.path.join(os.environ.get("LOCALAPPDATA", tempfile.gettempdir()),
                                                            "YunReal", "models")
    return os.path.join(root, "garmentcode", "src", "GarmentCode")


def load_garmentcode(src):
    """Import pygarment + the garment programs with the drawing libraries stubbed out."""
    if not os.path.isdir(os.path.join(src, "pygarment")):
        raise SystemExit("pack:garment is not installed: yunreal setup --packs garment")
    for name in ("cairosvg", "matplotlib", "matplotlib.pyplot"):
        sys.modules.setdefault(name, types.ModuleType(name))  # SVG / PNG export only, never called here
    sys.modules["matplotlib"].pyplot = sys.modules["matplotlib.pyplot"]
    sys.path.insert(0, src)
    import yaml
    from assets.bodies.body_params import BodyParameters
    from assets.garment_programs.meta_garment import MetaGarment
    return yaml, BodyParameters, MetaGarment


def set_path(design, dotted, value):
    node = design
    *head, leaf = dotted.split(".")
    for k in head:
        node = node[k]
    if leaf not in node:
        raise SystemExit(f"unknown design parameter: {dotted}")
    node[leaf] = value


def generate_pattern(src, body_cm, design_name, overrides):
    yaml, BodyParameters, MetaGarment = load_garmentcode(src)
    with open(os.path.join(src, "assets", "design_params", "default.yaml"), encoding="utf-8") as f:
        design = yaml.safe_load(f)["design"]
    for k, v in {**PRESETS[design_name], **overrides}.items():
        set_path(design, k, v)
    with tempfile.TemporaryDirectory() as d:  # BodyParameters only loads from a file
        p = os.path.join(d, "body.yaml")
        with open(p, "w", encoding="utf-8") as f:
            yaml.safe_dump({"body": body_cm}, f)
        body = BodyParameters(p)
    piece = MetaGarment(design_name, body, design)
    pattern = piece.assembly()
    if piece.is_self_intersecting():
        print("warning: GarmentCode reports self-intersecting panels", file=sys.stderr)
    return pattern.pattern, design


def settle_on_body(mesh, body_cm, extra, joints):
    """Adapts GarmentCode's placement (straight legs, axis at z = 0) to this character and marks the anchors.

    Only the start of the engine's assembly step moves; the flat pattern (rest lengths) stays. Adds
    `reach_m` per vertex: how far a vertex may leave the skin point it was draped on (0 = follows it
    and keeps its height during sewing, -1 = free): the waistband and the shoulder seams carry the garment."""
    p = np.array(mesh["positions"])
    crotch, waist = extra["crotch_height"] / 100, extra["waist_height"] / 100
    leg = np.array([joints[n] for n in ("foot_l", "calf_l", "thigh_l")])
    side = np.sign(p[:, 0])
    below = p[:, 1] < crotch
    x_at = lambda y: np.interp(y, leg[:, 1], leg[:, 0])
    p[:, 0] += np.where(below, side * (x_at(p[:, 1]) - x_at(crotch)), 0.0)
    ys = np.array([leg[0, 1], leg[1, 1], leg[2, 1], waist, joints["upperarm_l"][1]])
    zs = np.array([leg[0, 2], leg[1, 2], leg[2, 2], extra["centre_z"] / 100, joints["upperarm_l"][2]])
    p[:, 2] += np.interp(p[:, 1], ys, zs)
    mesh["positions"] = p.tolist()
    reach = np.full(len(p), -1.0)
    panel_of = np.zeros(len(p), int)
    for k, r in enumerate(mesh["panels"]):
        panel_of[r["first_vertex"]: r["first_vertex"] + r["vertex_count"]] = k
    names = [r["name"] for r in mesh["panels"]]
    is_torso = np.array(["torso" in n for n in names])
    is_band = np.array([n.startswith("wb") for n in names])
    band = is_band[panel_of]
    reach[band] = 0.012
    if band.any():
        # The waist line is the band's upper edge: open, or sewn to a bodice. It lies level at the real
        # waist, whatever the curve of the flat band, and keeps that height while the panels are sewn on.
        sewn = {i for pair in mesh["seams"] for i in pair}
        if is_torso.any():
            top = sorted({i if band[i] else j for i, j in mesh["seams"] if band[i] != band[j]
                          and is_torso[panel_of[j if band[i] else i]]})
        else:
            uses = Counter(frozenset((q[k], q[(k + 1) % 4])) for q in mesh["quads"] for k in range(4) if band[q[0]])
            top = sorted({v for e, n in uses.items() if n == 1 and not e <= sewn for v in e})
        flat = np.array(mesh["pattern_uv"])
        for i in np.nonzero(band)[0]:
            own = [t for t in top if panel_of[t] == panel_of[i]]
            p[i, 1] = waist - np.linalg.norm(flat[own] - flat[i], axis=1).min()
        mesh["positions"] = p.tolist()
        reach[top] = 0.0
    armpit = (body_cm["height"] - body_cm["head_l"] - body_cm["armscye_depth"]) / 100
    seam = [i for i, j in mesh["seams"] if is_torso[panel_of[i]] and is_torso[panel_of[j]]
            and names[panel_of[i]][-8:] != names[panel_of[j]][-8:]
            and min(p[i, 1], p[j, 1]) > armpit and abs(p[i, 0]) > 0.01]
    if seam:  # a 4 cm band around the shoulder seam, looser with the distance
        flat = np.array(mesh["pattern_uv"])
        both = set(seam) | {j for i, j in mesh["seams"] if i in set(seam)}
        for i in np.nonzero(is_torso[panel_of])[0]:
            own = [s for s in both if panel_of[s] == panel_of[i]]
            d = np.linalg.norm(flat[own] - flat[i], axis=1).min() if own else 1.0
            if d < 0.04:
                # The seam's outer end rides on the deltoid, which moves under the cloth when the arm swings.
                outer = np.clip((abs(p[i, 0]) - 0.08) / 0.1, 0.0, 1.0)
                reach[i] = 0.008 + 0.4 * d + 0.025 * outer
    mesh["reach_m"] = reach.round(4).tolist()


def build_garment(src, body, extra, joints, design, overrides=None, edge_cm=2.5, material="", grade=False):
    """Pattern -> placed quad mesh for one measured body (cm): (mesh dict, pattern spec).

    `grade`: section-wise ease (garment_grade.py) and a strain limit the engine lets the cloth out to."""
    cut = {k: v + EASE[design].get(k, 0.0) for k, v in body.items()}
    graded = {}
    if grade:
        graded = {"ease_cm": {k: round(v, 3) for k, v in garment_grade.ease(body, design).items() if v > 0}}
        cut = {k: v + graded["ease_cm"].get(k, 0.0) for k, v in cut.items()}
        if "shirt.width.v" in PRESETS[design]:
            graded["design"] = garment_grade.shirt_overrides(body, cut, PRESETS[design])
    spec, _ = generate_pattern(src, cut, design, {**graded.get("design", {}), **(overrides or {})})
    if grade and "shirt.width.v" in PRESETS[design]:
        graded["side_seam_cm"] = garment_grade.curve_side_seams(spec, body, cut)
    mesh = quad_mesh.mesh_pattern(spec, edge_cm)
    mesh["name"] = design
    if grade:
        mesh["grading"] = graded
        mesh["strain_limit"] = list(garment_grade.STRAIN_LIMIT)
    settle_on_body(mesh, body, extra, joints)
    finish(mesh, material, body)
    return mesh, spec


def measured_joints(path):
    """(body cm, extra, joint positions by name) of a character GLB."""
    body, extra = measure(path)
    _, _, _, names, joints, _, _ = read_character(path)
    return body, extra, dict(zip(names, joints))


def finish(mesh, material, body):
    if material:
        mesh["material"] = material
    mesh["body_cm"] = body or {}
    mesh["seams"] = sorted(mesh["seams"])  # GarmentCode's stitch order follows Python's hash seed
    for k, digits in (("positions", 5), ("pattern_uv", 5), ("uvs", 6)):
        mesh[k] = np.round(mesh[k], digits).tolist()


def write_garment(out, mesh, spec):
    out = os.path.abspath(out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    stem = out[: -len(".garment.json")] if out.endswith(".garment.json") else os.path.splitext(out)[0]
    quad_mesh.write_obj(stem + ".obj", mesh, mesh["name"])
    with open(stem + ".pattern.json", "w", encoding="utf-8") as f:
        json.dump({"pattern": spec}, f, indent=1, default=float)
    with open(out + ".tmp", "w", encoding="utf-8") as f:
        json.dump(mesh, f, separators=(",", ":"))
    os.replace(out + ".tmp", out)  # last and atomic: a watcher never sees half a garment
    print(json.dumps({"panels": len(mesh["panels"]), "vertices": len(mesh["positions"]), "quads": len(mesh["quads"]),
                      "seam_pairs": len(mesh["seams"]), "out": out}))


def parse_overrides(items):
    return {k: json.loads(v) if v[:1] in "-0123456789tfn[\"" else v for k, v in (s.split("=", 1) for s in items)}


def main(argv=None):
    ap = argparse.ArgumentParser(description="pack:garment (offline authoring)")
    ap.add_argument("--character", help="conditioned character .glb (measured)")
    ap.add_argument("--pattern", help="skip GarmentCode: mesh an existing *_specification.json")
    ap.add_argument("--design", default="tshirt_skirt", choices=sorted(PRESETS))
    ap.add_argument("--set", action="append", default=[], metavar="path=value", help="design parameter override")
    ap.add_argument("--edge-cm", type=float, default=2.5, help="target quad edge (cm)")
    ap.add_argument("--material", default="", help=".yun.mat.json written into the garment (relative to the scene)")
    ap.add_argument("--grade", action="store_true", help="ease by section and strain limits for heavy bodies (garment_grade.py)")
    ap.add_argument("--src", default=None, help="GarmentCode checkout (default: model cache)")
    ap.add_argument("--out", required=True, help="output .garment.json (also writes .obj and .pattern.json)")
    a = ap.parse_args(argv)
    if a.pattern:
        with open(a.pattern, encoding="utf-8") as f:
            spec = json.load(f)
        spec = spec.get("pattern", spec)
        mesh = quad_mesh.mesh_pattern(spec, a.edge_cm)
        mesh["name"] = a.design
        finish(mesh, a.material, None)
    else:
        if not a.character:
            ap.error("--character or --pattern is required")
        mesh, spec = build_garment(a.src or default_src(), *measured_joints(a.character), a.design,
                                   parse_overrides(a.set), a.edge_cm, a.material, a.grade)
    write_garment(a.out, mesh, spec)
    return 0


if __name__ == "__main__":
    sys.exit(main())
