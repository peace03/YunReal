#!/usr/bin/env python3
"""Solve camera and sun from ONE photo, using pixel coordinates a person read off it.

Method adapted (rewritten) from Prithvi-Web/cinematic-city-blender skill/.../matchmove
lens.py, level.py and sun.py (MIT, see LICENSE). This file reads no image, starts no process
and uses no network: the input is a JSON file of pixel coordinates (x right, y down).

  python -X utf8 -B tools/matchmove/photo_match.py points.json [--out solve.json]

Input keys (lines are [u1, v1, u2, v2]):
  width, height   size of the picture the pixels were read in (uncropped: the centre is assumed)
  verticals       2+ upright edges, far left and far right
  along           2+ level lines that are parallel in the world (kerbs, rails, floor joints)
  across          optional level lines at a right angle to `along`
  known           [u1, v1, u2, v2, metres] segments lying on the ground (3+ recommended)
  tall            [foot_u, foot_v, top_u, top_v, metres] upright things standing on the ground
  shadows         [foot_u, foot_v, tip_u, tip_v, caster_height_m] on the same flat ground
  camera_height_m optional, used when there is no `known` / `tall` ruler
Output follows YunReal conventions (yunreal/ecs/transform_math.hpp): Y up, camera looks -Z,
rotation_euler_deg = [pitch, yaw, roll] applied as Ry * Rx * Rz, fov_deg is vertical.
The camera yaw is 0 by definition; the sun azimuth is measured in that frame.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np

SENSOR_W_MM = 36.0
MM_RANGE = (10.0, 300.0)                              # 35 mm equivalent lenses a solve may return


def rotation(pitch: float, roll: float) -> np.ndarray:
    """Camera-to-world rotation for yaw 0 (radians): Rx(pitch) * Rz(roll)."""
    cp, sp, cr, sr = np.cos(pitch), np.sin(pitch), np.cos(roll), np.sin(roll)
    rx = np.array([[1, 0, 0], [0, cp, -sp], [0, sp, cp]])
    rz = np.array([[cr, -sr, 0], [sr, cr, 0], [0, 0, 1]])
    return rx @ rz


def line_miss(lines: np.ndarray, dirs_cam: np.ndarray, f: float) -> np.ndarray:
    """Pixel distance from each line end to the line through its midpoint and its vanishing point.

    lines: centred pixels. dirs_cam: (x right, y down, z forward). Works for points at infinity.
    """
    end, mid = lines[:, :2], (lines[:, :2] + lines[:, 2:]) / 2
    v = f * dirs_cam[:, :2] - mid * dirs_cam[:, 2:3]
    norm = np.maximum(np.linalg.norm(v, axis=1), 1e-9)
    a = end - mid
    return (a[:, 0] * v[:, 1] - a[:, 1] * v[:, 0]) / norm


def world_to_cam(d_world: np.ndarray, pitch: float, roll: float) -> np.ndarray:
    local = d_world @ rotation(pitch, roll)          # row vectors: R^T d
    return local * np.array([1.0, -1.0, -1.0])       # GL camera (y up, -z fwd) -> image axes


def residuals(x: np.ndarray, lines: np.ndarray, kinds: np.ndarray) -> np.ndarray:
    log_f, pitch, roll, heading = x
    s, c = np.sin(heading), np.cos(heading)
    world = np.array([[0.0, 1.0, 0.0], [s, 0.0, -c], [c, 0.0, s]])  # vertical, along, across
    f = float(np.exp(np.clip(log_f, 0.0, 20.0)))
    return line_miss(lines, world_to_cam(world, pitch, roll)[kinds], f)


def levmar(x0: np.ndarray, lines: np.ndarray, kinds: np.ndarray, iters: int = 60) -> tuple[np.ndarray, float]:
    """Levenberg-Marquardt with a numeric Jacobian (numpy only)."""
    x, lam = x0.copy(), 1e-2
    r = residuals(x, lines, kinds)
    cost = float(r @ r)
    for _ in range(iters):
        jac = np.empty((r.size, x.size))
        for i in range(x.size):
            step = np.zeros(x.size)
            step[i] = 1e-6
            jac[:, i] = (residuals(x + step, lines, kinds) - r) / 1e-6
        grad, hess = jac.T @ r, jac.T @ jac
        damp = lam * np.diag(np.maximum(np.diag(hess), 1e-9))
        delta = np.linalg.lstsq(hess + damp, -grad, rcond=None)[0]
        r_new = residuals(x + delta, lines, kinds)
        cost_new = float(r_new @ r_new)
        if cost_new < cost:
            x, r, cost, lam = x + delta, r_new, cost_new, lam * 0.3
            if np.linalg.norm(delta) < 1e-9:
                break
        else:
            lam *= 10
            if lam > 1e9:
                break
    return x, cost


def solve_lens(lines: np.ndarray, kinds: np.ndarray, width: int, start: np.ndarray | None = None) -> np.ndarray:
    """Returns [log focal_px, pitch, roll, heading]. Multi-start unless `start` is given."""
    if start is not None:
        return levmar(start, lines, kinds)[0]
    starts = [
        np.array([np.log(mm / SENSOR_W_MM * width), np.radians(p), 0.0, np.radians(h)])
        for mm in (20.0, 35.0, 70.0)
        for p in (-40.0, -15.0, 0.0, 15.0)
        for h in (-55.0, -10.0, 10.0, 55.0)
    ]
    # Rank all starts cheaply, then refine the best few.
    rough = sorted((levmar(s, lines, kinds, 12) for s in starts), key=lambda r: r[1])[:8]
    refined = sorted((levmar(r[0], lines, kinds) for r in rough), key=lambda r: r[1])
    for x, _ in refined:
        if plausible(x, width):
            return x
    raise ValueError("no plausible camera: lines may be mislabelled, or too short to fix the lens")


def plausible(x: np.ndarray, width: int) -> bool:
    mm = np.exp(min(x[0], 20.0)) / width * SENSOR_W_MM
    return bool(MM_RANGE[0] <= mm <= MM_RANGE[1] and abs(x[1]) < np.radians(85) and abs(x[2]) < np.radians(45))


class Camera:
    """Solved camera above flat ground y = 0, at (0, height, 0)."""

    def __init__(self, x: np.ndarray, width: int, height_px: int, height_m: float = 1.0):
        self.f = float(np.exp(x[0]))
        self.pitch, self.roll = float(x[1]), float(x[2])
        self.r = rotation(self.pitch, self.roll)
        self.centre = np.array([width / 2, height_px / 2])
        self.h = height_m

    def ray(self, uv: np.ndarray) -> np.ndarray:
        p = (np.asarray(uv, float) - self.centre) / self.f
        return self.r @ np.array([p[0], -p[1], -1.0])

    def ground(self, uv: np.ndarray) -> np.ndarray:
        d = self.ray(uv)
        if d[1] > -1e-6:
            raise ValueError(f"pixel {list(uv)} is on or above the horizon, not on the ground")
        return np.array([0.0, self.h, 0.0]) - d * (self.h / d[1])

    def height_of(self, foot_uv: np.ndarray, top_uv: np.ndarray) -> float:
        """Height of the upright line over `foot` that passes closest to the ray of `top`."""
        foot, c, d = self.ground(foot_uv), np.array([0.0, self.h, 0.0]), self.ray(top_uv)
        a = np.stack([np.array([0.0, 1.0, 0.0]), -d], 1)
        return float(np.linalg.lstsq(a, c - foot, rcond=None)[0][0])


def camera_height(data: dict, x: np.ndarray, width: int, height_px: int) -> tuple[float | None, list[float]]:
    unit = Camera(x, width, height_px, 1.0)
    rulers: list[float] = []
    for u1, v1, u2, v2, metres in data.get("known", []):
        rulers.append(metres / float(np.linalg.norm(unit.ground([u2, v2]) - unit.ground([u1, v1]))))
    for u1, v1, u2, v2, metres in data.get("tall", []):
        h = unit.height_of([u1, v1], [u2, v2])
        if h <= 0:
            raise ValueError("`tall` wants the foot first, then the top")
        rulers.append(metres / h)
    if rulers:
        return float(np.median(rulers)), rulers
    return data.get("camera_height_m"), rulers


def sun_from_shadows(shadows: list, cam: Camera) -> dict:
    vectors, elevations, azimuths = [], [], []
    for u1, v1, u2, v2, caster in shadows:
        away = cam.ground([u2, v2]) - cam.ground([u1, v1])    # foot -> tip points away from the sun
        length = float(np.hypot(away[0], away[2]))
        azimuths.append(float(np.degrees(np.arctan2(-away[0], -away[2]))))
        elevations.append(float(np.degrees(np.arctan2(caster, length))))
        vectors.append([-away[0] / length, -away[2] / length])
    m = np.median(np.array(vectors), axis=0)
    az = float(np.degrees(np.arctan2(m[0], m[1])))
    el = float(np.median(elevations))
    e, a = np.radians(el), np.radians(az)
    return {
        "elevation_deg": el,
        "azimuth_deg": az,
        "to_sun": [float(np.cos(e) * np.sin(a)), float(np.sin(e)), float(np.cos(e) * np.cos(a))],
        "directional_light_rotation_euler_deg": [-el, az, 0.0],
        "per_shadow_azimuth_deg": azimuths,
        "per_shadow_elevation_deg": elevations,
    }


def solve(data: dict, click_sigma_px: float = 0.5, samples: int = 60, seed: int = 0) -> dict:
    width, height_px = int(data["width"]), int(data["height"])
    groups = [data.get(k, []) for k in ("verticals", "along", "across")]
    if len(groups[0]) < 2 or len(groups[1]) < 2:
        raise ValueError("give two or more `verticals` and two or more `along` lines")
    centre = np.array([width / 2, height_px / 2] * 2)
    lines = np.array([line for g in groups for line in g], float) - centre
    kinds = np.array([i for i, g in enumerate(groups) for _ in g])
    x = solve_lens(lines, kinds, width)
    misfit = np.abs(residuals(x, lines, kinds))
    h_m, rulers = camera_height(data, x, width, height_px)
    cam = Camera(x, width, height_px, h_m if h_m else 1.0)
    f = cam.f
    out: dict = {
        "focal_px": f,
        "lens_mm_equiv_width": f / width * SENSOR_W_MM,
        "fov_deg": float(np.degrees(2 * np.arctan(height_px / 2 / f))),
        "camera_position": [0.0, h_m, 0.0] if h_m else None,
        "camera_rotation_euler_deg": [float(np.degrees(x[1])), 0.0, float(np.degrees(x[2]))],
        "line_misfit_px": [round(float(v), 3) for v in misfit],
        "warnings": [],
    }
    if misfit.max() > 1.5:
        out["warnings"].append("a line misses its vanishing point by more than 1.5 px: check the worst one")
    if rulers and max(rulers) / min(rulers) > 1.15:
        out["warnings"].append(f"rulers disagree by {100 * (max(rulers) / min(rulers) - 1):.0f} %")
    if data.get("shadows"):
        if not h_m:
            out["warnings"].append("no ruler or camera_height_m: sun skipped (elevation needs metres)")
        else:
            out["sun"] = sun_from_shadows(data["shadows"], cam)
    # Click-noise propagation for the lens only: repeat with jittered line ends.
    if samples:
        rng = np.random.default_rng(seed)
        trials = np.array([solve_lens(lines + rng.normal(0, click_sigma_px, lines.shape), kinds, width, x)
                           for _ in range(samples)])
        lo, hi = np.percentile(np.exp(trials[:, 0]) / width * SENSOR_W_MM, [16, 84])
        out["lens_mm_68pct"] = [float(lo), float(hi)]
        out["pitch_deg_std"] = float(np.degrees(trials[:, 1].std()))
        out["roll_deg_std"] = float(np.degrees(trials[:, 2].std()))
        if (hi - lo) / out["lens_mm_equiv_width"] > 0.12:
            out["warnings"].append("lens is loose: use longer lines, farther apart")
    return out


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("points", type=Path)
    p.add_argument("--out", type=Path)
    p.add_argument("--click-px", type=float, default=0.5, help="assumed click noise for the uncertainty range")
    args = p.parse_args(argv)
    try:
        result = solve(json.loads(args.points.read_text(encoding="utf-8")), args.click_px)
    except (OSError, ValueError, KeyError) as error:
        print(f"photo_match: {error}", file=sys.stderr)
        return 2
    text = json.dumps(result, indent=2)
    if args.out:
        args.out.write_text(text + "\n", encoding="utf-8")
    print(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
