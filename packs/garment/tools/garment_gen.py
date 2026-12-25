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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import quad_mesh  # noqa: E402
from body_measure import measure  # noqa: E402

PRESETS = {
    "tshirt": {"meta.upper.v": "Shirt"},
    "tshirt_skirt": {"meta.upper.v": "Shirt", "meta.bottom.v": "SkirtCircle", "meta.wb.v": "StraightWB"},
    "skirt": {"meta.bottom.v": "PencilSkirt", "meta.wb.v": "StraightWB"},
    "pants": {"meta.bottom.v": "Pants", "meta.wb.v": "StraightWB"},
}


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


def main(argv=None):
    ap = argparse.ArgumentParser(description="pack:garment (offline authoring)")
    ap.add_argument("--character", help="conditioned character .glb (measured)")
    ap.add_argument("--pattern", help="skip GarmentCode: mesh an existing *_specification.json")
    ap.add_argument("--design", default="tshirt_skirt", choices=sorted(PRESETS))
    ap.add_argument("--set", action="append", default=[], metavar="path=value", help="design parameter override")
    ap.add_argument("--edge-cm", type=float, default=2.5, help="target quad edge (cm)")
    ap.add_argument("--src", default=None, help="GarmentCode checkout (default: model cache)")
    ap.add_argument("--out", required=True, help="output .garment.json (also writes .obj and .pattern.json)")
    a = ap.parse_args(argv)
    body = None
    if a.pattern:
        with open(a.pattern, encoding="utf-8") as f:
            spec = json.load(f)
        spec = spec.get("pattern", spec)
    else:
        if not a.character:
            ap.error("--character or --pattern is required")
        body = measure(a.character)
        overrides = {k: json.loads(v) if v[:1] in "-0123456789tfn[\"" else v
                     for k, v in (s.split("=", 1) for s in a.set)}
        spec, _ = generate_pattern(a.src or default_src(), body, a.design, overrides)
    mesh = quad_mesh.mesh_pattern(spec, a.edge_cm)
    mesh["name"] = a.design
    mesh["body_cm"] = body or {}
    out = os.path.abspath(a.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    stem = out[: -len(".garment.json")] if out.endswith(".garment.json") else os.path.splitext(out)[0]
    with open(out, "w", encoding="utf-8") as f:
        json.dump(mesh, f)
    quad_mesh.write_obj(stem + ".obj", mesh, a.design)
    with open(stem + ".pattern.json", "w", encoding="utf-8") as f:
        json.dump({"pattern": spec}, f, indent=1, default=float)
    print(json.dumps({"panels": len(mesh["panels"]), "vertices": len(mesh["positions"]), "quads": len(mesh["quads"]),
                      "seam_pairs": len(mesh["seams"]), "out": out}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
