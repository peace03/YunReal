# Item 195 (Phase C2): gaze-design numbers from lit captures + level.sightline screen rectangles.
#   python -P docs/experiments/phase_c2/tools/gaze_check.py [--raw <dir>]
# Per (view, target): mean relative luminance Y and CIE L* inside the target rectangle vs a
# surround ring (the rectangle grown by 100 % per side, minus the rectangle): Weber contrast
# (Yt - Ys) / Ys and dL*; mean HSV saturation (pixels with V > 0.06) inside vs surround and the
# target's saturation percentile in the frame (status-light pop); and the frame's 5-zone L*
# histogram (Value Check: share of dark / mid / light). Frame-level focus: the target's mean L*
# minus the frame's mean L* and its luminance percentile in the frame (share of frame pixels darker
# than the target mean; 1.0 = the brightest thing on screen). Writes results/gaze_metrics.json.
import argparse
import glob
import json
import os

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
RESULTS = os.path.abspath(os.path.join(HERE, "..", "results"))


def load(path):
    rgb = np.asarray(Image.open(path).convert("RGB"), dtype=np.float64) / 255.0
    lin = np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)
    y = lin @ np.array([0.2126, 0.7152, 0.0722])
    lstar = np.where(y > 216 / 24389, 116 * np.cbrt(y) - 16, y * 24389 / 27)
    mx, mn = rgb.max(-1), rgb.min(-1)
    sat = np.where(mx > 1e-6, (mx - mn) / np.maximum(mx, 1e-6), 0.0)
    return y, lstar, sat, mx


def metrics(png, rect):
    y, lstar, sat, val = load(png)
    h, w = y.shape
    x0, y0, x1, y1 = rect
    px0, px1 = int(x0 * w), max(int(x0 * w) + 1, int(x1 * w))
    py0, py1 = int(y0 * h), max(int(y0 * h) + 1, int(y1 * h))
    gw, gh = px1 - px0, py1 - py0
    inner = np.zeros_like(y, dtype=bool)
    inner[py0:py1, px0:px1] = True
    outer = np.zeros_like(inner)
    outer[max(0, py0 - gh):min(h, py1 + gh), max(0, px0 - gw):min(w, px1 + gw)] = True
    ring = outer & ~inner
    yt, ys = y[inner].mean(), y[ring].mean() if ring.any() else float("nan")
    lit_t = inner & (val > 0.06)
    lit_s = ring & (val > 0.06)
    st = sat[lit_t].mean() if lit_t.any() else 0.0
    ss = sat[lit_s].mean() if lit_s.any() else 0.0
    pop = sat * val  # saturated and visible
    tpop = np.percentile(pop[inner], 95)
    rank = float((pop < tpop).mean())
    lt = lstar[inner].mean()
    lum_rank = float((lstar < lt).mean())
    zones = np.histogram(lstar, bins=[0, 20, 40, 60, 80, 101])[0] / lstar.size
    return {"rect_px": [px0, py0, px1, py1], "Y_target": yt, "Y_surround": ys,
            "weber": (yt - ys) / ys if ys > 1e-6 else None,
            "Lstar_target": lstar[inner].mean(), "Lstar_surround": lstar[ring].mean() if ring.any() else None,
            "dLstar": lstar[inner].mean() - (lstar[ring].mean() if ring.any() else 0.0),
            "sat_target": st, "sat_surround": ss, "sat_pop_percentile": rank,
            "frame_mean_Lstar": float(lstar.mean()), "dLstar_vs_frame": float(lt - lstar.mean()),
            "lum_percentile": lum_rank, "frame_sat_mean_lit": float(sat[val > 0.06].mean()) if (val > 0.06).any() else 0.0, "frame_zones_0_20_40_60_80": zones.round(4).tolist()}


def find_png(raw, tag):
    hits = sorted(glob.glob(os.path.join(raw, tag, "**", "*.png"), recursive=True))
    return hits[0] if hits else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--raw", default=os.path.join(os.environ["LOCALAPPDATA"], "YunReal", "phase_c2_shots", "raw"))
    a = ap.parse_args()
    out = {}
    for ver in ("v1", "v2"):
        path = os.path.join(RESULTS, f"upsilon_{ver}_sightline.json")
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as f:
            sl = json.load(f)
        for r in sl["results"]:
            png = find_png(a.raw, f"{ver}_{r['from']}")
            if not png or not r.get("in_frustum"):
                out[f"{ver}:{r['label']}"] = {"error": "no capture or off screen"}
                continue
            m = metrics(png, r["screen_rect"])
            m.update({"visible_fraction": r["visible_fraction"], "occupancy": r["screen_occupancy"],
                      "framing": r["framing"], "capture": os.path.relpath(png, a.raw)})
            out[f"{ver}:{r['label']}"] = m
    with open(os.path.join(RESULTS, "gaze_metrics.json"), "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1, default=float)
    for k, v in out.items():
        if "error" in v:
            print(f"{k:40s} {v['error']}")
        else:
            print(f"{k:40s} weber {v['weber']:+7.2f}  dL* {v['dLstar']:+6.1f}  sat {v['sat_target']:.2f}/{v['sat_surround']:.2f} "
                  f"pop%ile {v['sat_pop_percentile']:.3f}  frame L* {v['frame_mean_Lstar']:.1f}  "
                  f"vs frame {v['dLstar_vs_frame']:+5.1f} lum%ile {v['lum_percentile']:.3f}")


if __name__ == "__main__":
    main()
