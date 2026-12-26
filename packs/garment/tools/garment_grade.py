"""Phase J-3b: non-linear ease grading of pack:garment patterns.

A pattern drafted from girths alone gives every body the same few centimetres of ease. A heavy body needs
more, and not everywhere the same: the arms stand off the trunk, a belly pushes the front panel out, the
hips take the hem. Every offset below grows with the 1.5th power of how far a section is over its slim
reference, so slim bodies keep the design's own ease.

`body` is the GarmentCode body (cm) of body_measure.measure()."""
from __future__ import annotations

import numpy as np

# Strain left in the fitted cloth along warp / weft / bias; SewnPattern::strain_limit lets out the rest.
STRAIN_LIMIT = (0.015, 0.02, 0.03)


def excess(value, start, scale):
    return max(0.0, (value - start) / scale) ** 1.5


def sections(body):
    """How far each section is over a slim body (0 = slim, 1 = clearly heavy)."""
    return {
        "chest": excess(body["bust"] / body["height"], 0.50, 0.10),
        "belly": excess(max(body["waist"] / body["bust"] - 0.80, body["waist"] / body["height"] - 0.52), 0.0, 0.10),
        "hips": excess(body["hips"] / body["height"], 0.58, 0.10),
        # Protrusion: share of the waist girth in front of the side points; half and half is flat.
        "front": excess(1 - body["waist_back_width"] / body["waist"], 0.50, 0.06),
    }


def ease(body, design):
    """Extra ease in cm on top of garment_gen.EASE, per GarmentCode body key."""
    s = sections(body)
    chest, belly, hips = s["chest"], s["belly"], s["hips"]
    out = {"bust": 2.0 * chest, "back_width": 1.8 * chest, "shoulder_w": 1.0 * chest, "armscye_depth": 1.6 * chest, "neck_w": 0.5 * chest,
           "waist": 2.0 * belly, "waist_back_width": 0.5 * belly,  # three quarters go to the front: its dart gets narrower
           "hips": 2.4 * hips, "hip_back_width": 1.3 * hips, "leg_circ": 0.8 * hips}
    if design in ("tshirt", "tshirt_skirt"):
        out["back_width"] += 0.4 * belly
    cap = {"bust": 5.0, "back_width": 3.5, "armscye_depth": 3.0, "shoulder_w": 2.0, "neck_w": 1.0}  # a very stout chest: no bat wings
    return {k: min(v, cap.get(k, 6.0)) for k, v in out.items()}


def shirt_overrides(body, cut, preset):
    """The hem of a straight shirt lies on the hips, the bust alone sets its width: widen it to clear them."""
    width = preset["shirt.width.v"]
    s = sections(body)
    clear = body["hips"] * 1.05 + 2.0
    reach = min(max(preset["shirt.length.v"] - 1.0, 0.0) / 0.5, 1.0)  # a cropped shirt never gets there
    flare = 1.0 + reach * max(0.0, clear / (width * cut["bust"]) - 1.0)
    return {"shirt.flare.v": round(min(flare, 1.35), 4), "sleeve.end_width.v": round(preset["sleeve.end_width.v"] + 0.08 * min(s["chest"], 1.5), 4)}


def curve_side_seams(spec, body, cut):
    """Bows the straight side seams of the shirt out at belly height. Front and back get the same curve, so the
    seam lengths still match. Returns the sagitta in cm."""
    s = sections(body)
    sagitta = min(1.6 * s["belly"] + 0.8 * s["front"], 4.0)
    if sagitta < 0.1:
        return 0.0
    for name, panel in spec["panels"].items():
        if "torso" not in name:
            continue
        v = np.asarray(panel["vertices"], float)
        side = np.abs(v[:, 0]).max()
        for e in panel["edges"]:
            a, b = v[e["endpoints"][0]], v[e["endpoints"][1]]
            d = b - a
            # The outer seam: near the outline's widest point, running up.
            if e.get("curvature") or abs(d[1]) < 10 or abs(d[0]) > 0.5 * abs(d[1]) or max(abs(a[0]), abs(b[0])) < 0.8 * side or min(abs(a[0]), abs(b[0])) < 1:
                continue
            low = min(a[1], b[1])
            belly = cut["height"] - cut["head_l"] - cut["waist_line"] - (panel["translation"][1] + low)
            t = float(np.clip(belly / abs(d[1]), 0.25, 0.75))
            t = t if d[1] > 0 else 1 - t
            outward = np.sign(a[0]) * np.sign(-d[1])  # sign of the control point's offset along (-dy, dx)
            e["curvature"] = {"type": "quadratic", "params": [[t, float(outward * 2 * sagitta / np.linalg.norm(d))]]}
    return round(sagitta, 3)
