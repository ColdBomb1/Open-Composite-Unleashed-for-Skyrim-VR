import unittest
import tempfile
from pathlib import Path

import numpy as np

from afw_parallax_capture_audit import camera, camera_difference, depth_metrics, projection_contract


class ParallaxCaptureTests(unittest.TestCase):
    def fixture(self, target=.95, history=.93):
        size = 8
        constants = np.zeros(128, np.float32)
        constants[16:18] = size
        constants[52:68] = np.eye(4).ravel()
        p = {"target-depth": np.full((size, size, 1), target),
             "history-depth": np.full((size, size, 1), history),
             "history-color": np.ones((size, size, 4)),
             "target-mask": np.zeros((size, size, 1)),
             "history-mask": np.zeros((size, size, 1)),
             "after-history": np.zeros((size, size, 4))}
        return p, constants, (0, 0, size, size)

    def test_stationary_depth_domain_mismatch_rejects_handfree_history(self):
        report, _ = depth_metrics(*self.fixture())
        self.assertEqual(report["cpu_actual_acceptance_mismatch_interior"], 0)
        self.assertEqual(report["valid_projection_but_depth_disagreement_pixels"], 49)
        self.assertEqual(report["half_weight_valid_hand_free_history_pixels"], 49)
        self.assertEqual(report["projected_same_eye_motion_pixels"]["max"], 0)
        self.assertAlmostEqual(report["closest_history_tap_signed_expected_minus_history"]["median"], .02, places=6)

    def test_identical_geometry_accepts(self):
        p, constants, crop = self.fixture(history=.95)
        p["after-history"][..., 3] = 1
        report, _ = depth_metrics(p, constants, crop)
        self.assertEqual(report["cpu_history_accepted_interior"], 49)
        self.assertEqual(report["cpu_actual_acceptance_mismatch_interior"], 0)
        self.assertEqual(report["valid_projection_but_depth_disagreement_pixels"], 0)

    def test_masked_history_is_not_called_depth_only_failure(self):
        p, constants, crop = self.fixture()
        p["history-mask"][:] = 255
        report, _ = depth_metrics(p, constants, crop)
        self.assertEqual(report["half_weight_valid_hand_free_history_pixels"], 0)
        self.assertEqual(report["valid_projection_but_depth_disagreement_pixels"], 0)
        self.assertIsNone(report["closest_history_tap_signed_expected_minus_history"])

    def test_crop_boundary_never_certified_by_clamping(self):
        p, constants, crop = self.fixture()
        report, _ = depth_metrics(p, constants, crop)
        self.assertEqual(report["world_four_tap_interior_pixels"], 49)
        self.assertEqual(report["uncaptured_footprint_world_pixels"], 15)

    def test_small_camera_rotation_and_translation(self):
        previous = {"view": np.eye(4), "position": np.zeros(3), "actor": np.ones(3)}
        current = {k: a.copy() for k, a in previous.items()}
        angle = np.radians(.1)
        current["view"][:2, :2] = ((np.cos(angle), -np.sin(angle)), (np.sin(angle), np.cos(angle)))
        current["position"][0] = .02
        report = camera_difference(previous, current)
        self.assertAlmostEqual(report["view_rotation_delta_degrees"], .1)
        self.assertAlmostEqual(report["camera_position_delta_length_engine_units"], .02)
        self.assertEqual(report["actor_position_delta_engine_units"], [0, 0, 0])

    def test_nonrotation_view_does_not_claim_angle(self):
        previous = {"view": np.eye(4), "position": np.zeros(3), "actor": np.ones(3)}
        current = {k: a.copy() for k, a in previous.items()}
        current["view"][0, 0] = 2
        self.assertIsNone(camera_difference(previous, current)["view_rotation_delta_degrees"])

    def test_camera_presence_fields_are_bitmasks(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "camera.bin"
            values = np.zeros(75, dtype="<f4")
            bits = values.view("<u4")
            bits[48], bits[74] = 7, 15
            values[49:65] = np.eye(4).ravel()
            path.write_bytes(values.tobytes())
            np.testing.assert_array_equal(camera(path)["view"], np.eye(4))
            bits[74] = 3  # Camera position not present.
            path.write_bytes(values.tobytes())
            with self.assertRaisesRegex(ValueError, "metadata"):
                camera(path)

    def test_projection_near_far_derived_from_actual_view_projection(self):
        near, far = 13., 350000.
        projection = np.zeros((4, 4))
        projection[0, 0], projection[1, 1] = .86, .87
        projection[2, :] = [-.2, .16, far/(far-near), 1]
        projection[3, 2] = -near*far/(far-near)
        view = np.eye(4)
        angle = .4
        view[:2, :2] = [[np.cos(angle), -np.sin(angle)], [np.sin(angle), np.cos(angle)]]
        r = projection_contract({"view": view, "current_vp": view @ projection})
        self.assertTrue(r["conventional_lh_d3d_projection"])
        self.assertAlmostEqual(r["derived_near_engine_units"], near)
        self.assertAlmostEqual(r["derived_far_engine_units"], far, places=4)
        r = projection_contract({"view": view, "current_vp": np.eye(4)})
        self.assertFalse(r["conventional_lh_d3d_projection"])
        self.assertIsNone(r["derived_near_engine_units"])

    def test_tiny_rotation_not_lost_to_rounded_trace(self):
        previous = {"view": np.eye(4), "position": np.zeros(3), "actor": np.ones(3)}
        current = {k: a.copy() for k, a in previous.items()}
        angle = np.radians(.002)
        current["view"][:2, :2] = np.array([[np.cos(angle), -np.sin(angle)],
                                           [np.sin(angle), np.cos(angle)]], dtype="<f4")
        self.assertAlmostEqual(camera_difference(previous, current)["view_rotation_delta_degrees"], .002, places=6)


if __name__ == "__main__":
    unittest.main()
