import tempfile
import unittest
from pathlib import Path

import numpy as np

from refscore.face import (alignment, bind_surface, epipolar_bound, errors, file_digest,
                           project, read_locked, surface_points, triangulate)


class FaceGateTests(unittest.TestCase):
    def setUp(self):
        self.points = np.array([[20, 20], [83, 20], [48, 42], [50, 71],
                                [50, 88], [50, 1], [50, 135]], dtype=float)
        self.eligible = np.arange(5)
        self.mm_per_px = .7

    def test_single_pupil_and_outline_offsets(self):
        for index in (0, 4):
            for shift, passed in ((0, True), (1, True), (2, False), (6, False)):
                with self.subTest(index=index, shift=shift):
                    changed = self.points.copy()
                    changed[index, 0] += shift
                    error = errors(self.points[:5], changed[:5], self.mm_per_px)
                    self.assertEqual(error["max_px"], shift)
                    self.assertAlmostEqual(error["rms_px"], shift / np.sqrt(5))
                    self.assertAlmostEqual(error["max_mm"], shift * self.mm_per_px)
                    self.assertEqual(error["passed"], passed)

    def test_alignment_detects_scale_and_translation_without_warping_gate(self):
        moved = self.points + [3, -4]
        shifted = alignment(self.points, moved, self.eligible, self.mm_per_px)
        self.assertAlmostEqual(shifted["correction"]["max_px"], 5)
        self.assertFalse(shifted["raw"]["passed"])
        zoomed = 1.05 * self.points
        scaled = alignment(self.points, zoomed, self.eligible, self.mm_per_px)
        self.assertAlmostEqual(scaled["scale"], 1 / 1.05)
        self.assertAlmostEqual(scaled["correction"]["max_px"], .05 * np.linalg.norm(self.points[4]))
        self.assertFalse(scaled["raw"]["passed"])
        self.assertTrue(scaled["residual"]["passed"])

    def test_nonface_coordinates_do_not_change_alignment(self):
        changed = self.points.copy()
        changed[-2:] += [[1000, -200], [-180, 2200]]
        self.assertEqual(alignment(self.points, self.points, self.eligible, self.mm_per_px),
                         alignment(self.points, changed, self.eligible, self.mm_per_px))

    def test_locked_input_rejects_changes(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "annotation.json"
            path.write_bytes(b"{}")
            digest = file_digest(path)
            self.assertEqual(read_locked(path, digest), b"{}")
            path.write_bytes(b"[]")
            with self.assertRaises(ValueError):
                read_locked(path, digest)

    def test_binding_and_projection_use_fixed_triangle_weights(self):
        matrix = np.eye(3, 4)
        vertices = np.array([[0., 0, 2], [4, 0, 2], [0, 4, 2]])
        far = 3 * vertices
        vertices = np.vstack((far, vertices))
        triangles = np.array([[0, 1, 2], [3, 4, 5]])
        faces, weights = bind_surface(matrix, vertices, triangles, [[.5, .5]])
        np.testing.assert_array_equal(faces, [1])
        np.testing.assert_allclose(weights, [[.5, .25, .25]])
        vertices[3:, 0] += 2
        points = surface_points(vertices, triangles, faces, weights)
        np.testing.assert_allclose(project(matrix, points), [[1.5, .5]])
        with self.assertRaises(ValueError):
            bind_surface(matrix, vertices, triangles, [[-10, -10]])

    def test_triangulation_and_incompatible_views(self):
        cameras = [np.diag([100., 100., 1.]) @ np.c_[np.eye(3), [x, 0, 0]]
                   for x in (-1, 0, 1)]
        point = [0.1, .2, 4.]
        pixels = np.array([project(camera, point) for camera in cameras])
        recovered, rendered = triangulate(cameras, pixels)
        np.testing.assert_allclose(recovered, point)
        np.testing.assert_allclose(rendered, pixels)
        pixels[0, 1] += 6
        _, rendered = triangulate(cameras, pixels)
        self.assertAlmostEqual(epipolar_bound(*cameras[:2], *pixels[:2]), 3)
        self.assertGreaterEqual(np.linalg.norm(rendered - pixels, axis=1).max(), 3)


if __name__ == "__main__":
    unittest.main()
