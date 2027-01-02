"""Synthetic scenes with a known camera and sun, measured error of photo_match.

No photo is involved: 3D points are projected with an independent pinhole model
(engine Euler order Ry * Rx * Rz) and jittered like hand clicks.

  python -X utf8 -B tools/matchmove/tests/test_photo_match.py             # unit tests
  python -X utf8 -B tools/matchmove/tests/test_photo_match.py --report    # error table
"""
from __future__ import annotations

import sys
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import photo_match  # noqa: E402

W, H = 1600, 900


def _rot(axis: int, a: float) -> np.ndarray:
    c, s = np.cos(a), np.sin(a)
    m = np.eye(3)
    i, j = [(1, 2), (2, 0), (0, 1)][axis]
    m[i, i] = m[j, j] = c
    m[i, j], m[j, i] = -s, s
    return m


class Scene:
    def __init__(self, rng: np.random.Generator, k1: float = 0.0):
        self.rng, self.k1 = rng, k1
        self.mm = rng.uniform(24, 70)
        self.f = self.mm / 36 * W
        self.pitch = rng.uniform(-25, 3)
        self.roll = rng.uniform(-4, 4)
        self.heading = rng.uniform(-40, 40)          # direction of the `along` lines
        self.h = rng.uniform(1.4, 6.0)
        self.el = rng.uniform(20, 60)
        self.az = rng.uniform(-180, 180)
        self.r = _rot(0, np.radians(self.pitch)) @ _rot(2, np.radians(self.roll))
        a = np.radians(self.heading)
        self.along = np.array([np.sin(a), 0.0, -np.cos(a)])
        self.across = np.array([np.cos(a), 0.0, np.sin(a)])

    def project(self, p: np.ndarray) -> np.ndarray | None:
        q = self.r.T @ (p - np.array([0.0, self.h, 0.0]))
        if q[2] > -0.5:
            return None
        n = np.array([q[0], -q[1]]) / -q[2]
        n = n * (1 + self.k1 * (n @ n))              # optional radial lens distortion
        uv = n * self.f + np.array([W / 2, H / 2])
        inside = -0.02 * W < uv[0] < 1.02 * W and -0.02 * H < uv[1] < 1.02 * H
        return uv if inside else None

    def ground_point(self) -> np.ndarray | None:
        uv = self.rng.uniform([0.05 * W, 0.55 * H], [0.95 * W, 0.97 * H])
        n = (uv - [W / 2, H / 2]) / self.f
        d = self.r @ np.array([n[0], -n[1], -1.0])
        if d[1] > -0.03:
            return None
        p = np.array([0.0, self.h, 0.0]) - d * (self.h / d[1])
        return p if np.linalg.norm(p) < 60 else None

    def segment(self, start, direction: np.ndarray, length: float, min_px: float):
        a, b = self.project(start), self.project(start + direction * length)
        if a is None or b is None or np.linalg.norm(a - b) < min_px:
            return None
        return [*a, *b]

    def collect(self, count: int, make) -> list:
        out = []
        for _ in range(3000):
            item = make()
            if item is not None:
                out.append(item)
            if len(out) == count:
                return out
        raise RuntimeError("scene does not fit the frame")

    def points(self, sigma: float) -> dict:
        up = np.array([0.0, 1.0, 0.0])

        def vertical():
            p = self.ground_point()
            return None if p is None else self.segment(p, up, self.rng.uniform(1.5, 6), 120)

        def level(direction):
            def make():
                p = self.ground_point()
                return None if p is None else self.segment(p, direction, self.rng.uniform(2, 12), 150)
            return make

        def known():
            p = self.ground_point()
            if p is None:
                return None
            length = self.rng.uniform(2, 5)
            a = self.rng.uniform(0, 2 * np.pi)
            s = self.segment(p, np.array([np.cos(a), 0, np.sin(a)]), length, 100)
            return None if s is None else [*s, length]

        to_away = -np.array([np.sin(np.radians(self.az)), 0, np.cos(np.radians(self.az))])

        def shadow():
            p = self.ground_point()
            if p is None:
                return None
            s = self.segment(p, to_away, 1.75 / np.tan(np.radians(self.el)), 30)
            return None if s is None else [*s, 1.75]

        data = {
            "width": W, "height": H,
            "verticals": self.collect(4, vertical),
            "along": self.collect(3, level(self.along)),
            "known": self.collect(3, known),
            "shadows": self.collect(5, shadow),
        }

        def jitter(row, n=4):
            return [v + self.rng.normal(0, sigma) if i < n else v for i, v in enumerate(row)]

        for key in ("verticals", "along", "known", "shadows"):
            data[key] = [jitter(row) for row in data[key]]
        return data


def errors(sigma: float, trials: int, k1: float = 0.0, seed: int = 1, samples: int = 0) -> dict[str, np.ndarray]:
    rng = np.random.default_rng(seed)
    rows: list[list[float]] = []
    failed = 0
    loose: list[bool] = []
    while len(rows) + failed < trials:
        scene = Scene(rng, k1)
        try:
            data = scene.points(sigma)
        except RuntimeError:
            continue
        try:
            out = photo_match.solve(data, max(sigma, 0.5), samples=samples)
            pos, sun = out["camera_position"], out["sun"]
        except (ValueError, KeyError, np.linalg.LinAlgError):
            failed += 1
            continue
        daz = (sun["azimuth_deg"] - scene.az + 180) % 360 - 180
        rows.append([
            100 * abs(out["lens_mm_equiv_width"] / scene.mm - 1),
            abs(out["camera_rotation_euler_deg"][0] - scene.pitch),
            abs(out["camera_rotation_euler_deg"][2] - scene.roll),
            100 * abs(pos[1] / scene.h - 1),
            abs(daz),
            abs(sun["elevation_deg"] - scene.el),
        ])
        loose.append(any("loose" in w for w in out["warnings"]))
    a = np.array(rows)
    names = ["lens_%", "pitch_deg", "roll_deg", "cam_height_%", "sun_azimuth_deg", "sun_elevation_deg"]
    result = {n: a[:, i] for i, n in enumerate(names)}
    result["failed"] = np.array([failed])
    result["loose"] = np.array(loose)
    return result


class PhotoMatchTest(unittest.TestCase):
    def test_exact_points_recover_truth(self):
        e = errors(0.0, 20)
        self.assertEqual(int(e["failed"][0]), 0)
        for name, limit in [("lens_%", 0.01), ("pitch_deg", 0.01), ("roll_deg", 0.01),
                            ("cam_height_%", 0.01), ("sun_azimuth_deg", 0.01), ("sun_elevation_deg", 0.01)]:
            self.assertLess(e[name].max(), limit, name)

    def test_half_pixel_clicks_stay_close(self):
        e = errors(0.5, 40)
        self.assertEqual(int(e["failed"][0]), 0)
        # Regression bounds for the synthetic distribution, not a quality promise on real photos.
        for name, limit in [("lens_%", 3), ("pitch_deg", 0.5), ("roll_deg", 0.5),
                            ("cam_height_%", 4), ("sun_azimuth_deg", 2), ("sun_elevation_deg", 2)]:
            self.assertLess(np.median(e[name]), limit, name)

    def test_too_few_lines_is_rejected(self):
        with self.assertRaises(ValueError):
            photo_match.solve({"width": W, "height": H, "verticals": [[0, 0, 0, 100]], "along": []})


def report() -> None:
    print("sigma_px  k1      n  fail  " + "median / p95 per metric")
    for sigma, k1 in [(0.0, 0.0), (0.5, 0.0), (1.0, 0.0), (2.0, 0.0), (0.5, -0.05)]:
        e = errors(sigma, 200, k1)
        failed = int(e.pop("failed")[0])
        e.pop("loose")
        cells = "  ".join(f"{k}={np.median(v):.2f}/{np.percentile(v, 95):.2f}" for k, v in e.items())
        print(f"{sigma:<8} {k1:<6} {200 - failed:>3}  {failed:<4}  {cells}")
    e = errors(0.5, 200, samples=30)
    failed, loose = int(e.pop("failed")[0]), e.pop("loose")
    for label, mask in [("no warning", ~loose), ("lens loose", loose)]:
        cells = "  ".join(f"{k}={np.median(v[mask]):.2f}/{np.percentile(v[mask], 95):.2f}" for k, v in e.items())
        print(f"sigma 0.5, {label}: n={int(mask.sum())}  {cells}")


if __name__ == "__main__":
    if "--report" in sys.argv:
        report()
    else:
        unittest.main()
