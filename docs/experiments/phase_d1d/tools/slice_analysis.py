# Item 208 (Phase D1-d): slice evidence from slice_playthrough.py results.
#   python -P docs/experiments/phase_d1d/tools/slice_analysis.py
# 1. Before / after sheets per segment (fixed designer view, no hints | camera director + hints),
#    committed as JPEG in shots/ and copied to %LOCALAPPDATA%/YunReal/phase_d1d_shots.
# 2. Gaze numbers per segment and kind (phase_c2 gaze_check.metrics inside the level.sightline
#    rectangle of the segment's key object): visible fraction, screen occupancy, framing, dL* vs
#    surround (luminance contrast), saturation pop percentile; Value Check = CIE L* of the lit
#    frame (checked against the engine's debug_view 1 captures of the same views).
# 3. Greybox telemetry heatmaps (dwell, gaze) over the floor plan of the generator's colliders.
# Writes results/slice_gaze.json and shots/*.jpg.
import json
import os
import shutil
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
D1D = os.path.abspath(os.path.join(HERE, ".."))
REPO = os.path.abspath(os.path.join(D1D, "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "docs", "experiments", "phase_c2", "tools"))
sys.path.insert(0, os.path.join(REPO, "samples", "skyline42", "tools"))
from gaze_check import load, metrics  # noqa: E402

sys.path.insert(0, HERE)
from slice_playthrough import SEGMENTS  # noqa: E402

SHOTS = os.path.join(D1D, "shots")
RESULTS = os.path.join(D1D, "results")
COPY = os.path.join(os.environ.get("LOCALAPPDATA", ""), "YunReal", "phase_d1d_shots")


def save(img, name, quality=90):
    os.makedirs(SHOTS, exist_ok=True)
    os.makedirs(COPY, exist_ok=True)
    out = os.path.join(SHOTS, f"{name}.jpg")
    img.convert("RGB").save(out, quality=quality)
    shutil.copy2(out, os.path.join(COPY, f"{name}.jpg"))
    print(out)
    return out


def font(size):
    for f in ("arial.ttf", "segoeui.ttf"):
        try:
            return ImageFont.truetype(f, size)
        except OSError:
            pass
    return ImageFont.load_default()


def label(img, text, rect=None):
    d = ImageDraw.Draw(img)
    if rect:
        w, h = img.size
        d.rectangle([rect[0] * w, rect[1] * h, rect[2] * w, rect[3] * h], outline=(255, 220, 0), width=3)
    d.rectangle([0, 0, img.size[0], 44], fill=(0, 0, 0))
    d.text((12, 8), text, fill=(255, 255, 255), font=font(26))
    return img


def sheet(a, b, la, lb, ra=None, rb=None):
    x = label(Image.open(a).convert("RGB"), la, ra)
    y = label(Image.open(b).convert("RGB"), lb, rb)
    w, h = x.size[0] // 2, x.size[1] // 2
    out = Image.new("RGB", (w * 2 + 8, h), (255, 255, 255))
    out.paste(x.resize((w, h), Image.LANCZOS), (0, 0))
    out.paste(y.resize((w, h), Image.LANCZOS), (w + 8, 0))
    return out


def first(sl):
    return (sl.get("results") or [sl])[0]


CHARACTERS = {"SN4", "Varga", "Mira", "Officer"}


def rect_of(sl):
    """Screen rectangle of the key object; None for characters (feet-origin unit bounds, not the body)."""
    sl = first(sl)
    return None if sl.get("target") in CHARACTERS else sl.get("screen_rect")


def gaze(png, sl):
    rect = rect_of(sl)
    sl = first(sl)
    row = {"visible_fraction": sl.get("visible_fraction"), "screen_occupancy": sl.get("screen_occupancy"),
           "framing": sl.get("framing"), "pass": sl.get("pass")}
    if rect and rect[2] > rect[0] and rect[3] > rect[1] and sl.get("framing") != "off_screen":
        m = metrics(os.path.join(REPO, png), rect)
        row.update({k: (round(float(m[k]), 4) if m[k] is not None else None)
                    for k in ("dLstar", "weber", "sat_pop_percentile", "lum_percentile", "frame_mean_Lstar")})
        row["zones_0_20_40_60_80"] = m["frame_zones_0_20_40_60_80"]
    return row


def value_check_match(rep):
    """Mean |L* (lit, Python) - engine debug_view 1 gray| over the views captured both ways."""
    out = {}
    for view, vpng in (rep.get("value_check") or {}).items():
        lit = None
        for seg, row in zip(SEGMENTS, rep["segments"]):
            if rep["kind"] == "before" and seg["view"] == view:
                lit = row["png"]  # the last segment seen from this view
        if view == "Camera" and rep["kind"] == "after":
            lit = rep["segments"][-1]["png"]
        if lit is None:
            continue
        _, lstar, _, _ = load(os.path.join(REPO, lit))
        g = np.asarray(Image.open(os.path.join(REPO, vpng)).convert("L"), dtype=np.float64) / 255.0 * 100.0
        out[view] = {"mean_abs_dL": round(float(np.abs(g - lstar).mean()), 3), "engine_png": vpng, "lit_png": lit}
    return out


def floor_plan(grid):
    import gen_skyline42_d1d as gen  # noqa: E402

    s = gen.build("show")
    ox, oz = grid["origin"]
    cm, nx, nz = grid["cell_m"], grid["cells_x"], grid["cells_z"]
    px = 24
    img = Image.new("RGB", (nx * px, nz * px), (24, 24, 28))
    d = ImageDraw.Draw(img)
    for e in s.entities:
        c = e["components"]
        if "Collider" in c and c.get("RigidBody", {}).get("motion_type") == "static":
            p, h = c["Transform"]["position"], c["Collider"]["half_extents"]
            if p[1] - h[1] > 2.5:
                continue
            x0, x1 = (p[0] - h[0] - ox) / cm * px, (p[0] + h[0] - ox) / cm * px
            z0, z1 = (p[2] - h[2] - oz) / cm * px, (p[2] + h[2] - oz) / cm * px
            fill = (70, 70, 78) if p[1] < 0 else (150, 150, 160)
            d.rectangle([x0, z0, x1, z1], fill=fill)
    return img, px


def heat(tele, key, title):
    g = tele["grid"]
    base, px = floor_plan(g)
    v = np.asarray(tele[key], dtype=np.float64).reshape(g["cells_z"], g["cells_x"])
    norm = v / v.max() if v.max() > 0 else v
    over = Image.new("RGBA", base.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(over)
    for z in range(g["cells_z"]):
        for x in range(g["cells_x"]):
            t = norm[z, x]
            if t <= 0:
                continue
            col = (int(255 * min(1, 2 * t)), int(255 * max(0, 1 - abs(2 * t - 1) * 1.2)), int(255 * max(0, 1 - 2 * t)))
            d.rectangle([x * px, z * px, (x + 1) * px - 1, (z + 1) * px - 1], fill=col + (int(90 + 150 * t),))
    img = Image.alpha_composite(base.convert("RGBA"), over).convert("RGB")
    if key == "dwell_s" and tele.get("route"):
        pts = [((r[1] - g["origin"][0]) / g["cell_m"] * px, (r[3] - g["origin"][1]) / g["cell_m"] * px)
               for r in tele["route"] if len(r) >= 4]
        if len(pts) > 1:
            ImageDraw.Draw(img).line(pts, fill=(255, 255, 255), width=2)
    big = Image.new("RGB", (img.size[0], img.size[1] + 40), (0, 0, 0))
    big.paste(img, (0, 40))
    ImageDraw.Draw(big).text((10, 8), f"{title}  max {v.max():.2f} s / cell ({g['cell_m']} m), -z up",
                             fill=(255, 255, 255), font=font(22))
    return big


def main():
    with open(os.path.join(RESULTS, "slice_after.json"), encoding="utf-8") as f:
        after = json.load(f)
    with open(os.path.join(RESULTS, "slice_before.json"), encoding="utf-8") as f:
        before = json.load(f)
    out = {"segments": [], "value_check_vs_lit": {"after": value_check_match(after),
                                                    "before": value_check_match(before)}}
    for i, (a, b) in enumerate(zip(after["segments"], before["segments"])):
        name = a["segment"]
        row = {"segment": name, "key_after": gaze(a["png"], a["sightline"]), "key_before": gaze(b["png"], b["sightline"]),
               "camera": {k: a["camera"]["stats"][k] for k in ("frames", "penetration_frames", "occluded_frames",
                                                               "pops", "cuts", "max_step_m", "max_step_deg")},
               "shot": a["camera"]["active"], "perf_after": a.get("perf"), "perf_before": b.get("perf")}
        out["segments"].append(row)
        la = f"AFTER  {i} {name}: director ({a['camera']['active']}) + hints"
        lb = f"BEFORE {i} {name}: fixed view {b['png'].split('/')[-2]}"
        save(sheet(b["png"], a["png"], lb, la, rect_of(b["sightline"]), rect_of(a["sightline"])),
             f"d1d_{i}_{name}_before_after")
        if a.get("png_hint") and b.get("png_hint"):
            hint = a.get("hint", {})
            save(sheet(b["png_hint"], a["png_hint"], f"BEFORE {name}: idle, no hint",
                       f"AFTER {name}: hint L{hint.get('level')} -> {hint.get('target')} '{hint.get('text', '')[:40]}'"),
                 f"d1d_{i}_{name}_hint_before_after")
    tele_path = os.path.join(REPO, after["telemetry_path"])
    with open(tele_path, encoding="utf-8") as f:
        tele = json.load(f)
    save(heat(tele, "dwell_s", "Dwell (SN-4 feet) + route"), "d1d_heatmap_dwell")
    save(heat(tele, "gaze_s", "Gaze (camera centre ray hits)"), "d1d_heatmap_gaze")
    vcs = [v for v in (after.get("value_check") or {}).values()][:1] + \
          [v for k, v in sorted((before.get("value_check") or {}).items())][:3]
    if vcs:
        ims = [Image.open(os.path.join(REPO, p)).convert("RGB").resize((960, 540), Image.LANCZOS) for p in vcs]
        grid = Image.new("RGB", (960 * 2 + 8, 540 * 2 + 8), (255, 255, 255))
        for k, im in enumerate(ims):
            grid.paste(im, ((k % 2) * 968, (k // 2) * 548))
        save(grid, "d1d_value_check")
    with open(os.path.join(RESULTS, "slice_gaze.json"), "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1)
    print(json.dumps(out["value_check_vs_lit"], indent=1)[:800])


if __name__ == "__main__":
    main()
