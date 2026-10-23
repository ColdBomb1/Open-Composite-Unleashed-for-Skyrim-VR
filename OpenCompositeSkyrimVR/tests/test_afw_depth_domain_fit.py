import unittest

import numpy as np

from afw_depth_domain_fit import affine, erode, gather_depth, native_boundary, plane_fit, shift_challenge


class DepthDomainFitTests(unittest.TestCase):
    def test_exact_affine_identified_without_interpreting_near_plane(self):
        x = np.linspace(.8, .98, 100).reshape(10, 10)
        y = 1.625 * x - .625
        report = affine(x, y, np.ones(x.shape, bool))
        self.assertAlmostEqual(report["ordinary"]["slope"], 1.625)
        self.assertAlmostEqual(report["ordinary"]["intercept"], -.625)
        self.assertLess(report["ordinary"]["rms_all_raw_depth"], 1e-12)

    def test_degenerate_fit_not_reported_as_identity(self):
        x = np.ones((10, 10))
        self.assertFalse(affine(x, x, np.ones(x.shape, bool))["fit_available"])

    def test_mask_excludes_foreground_before_fitting(self):
        x = np.linspace(.8, .98, 100).reshape(10, 10)
        y = x.copy()
        y[:5] = .1
        mask = np.ones(x.shape, bool)
        mask[:5] = False
        self.assertAlmostEqual(affine(x, y, mask)["ordinary"]["slope"], 1)

    def test_plane_patch_does_not_resolve_grid_vs_depth_ambiguity(self):
        yy, xx = np.indices((10, 10))
        z = .9 + .001 * xx + .002 * yy
        r = plane_fit(z, np.ones(z.shape, bool))
        np.testing.assert_allclose(r["depth_per_crop_pixel_x_y_intercept"], [.001, .002, .9], atol=1e-12)
        self.assertLess(r["rms_raw_depth"], 1e-12)

    def test_gather_requires_four_captured_same_class_taps(self):
        size = 8
        c = np.zeros(128, np.float32)
        c[16:18] = size
        c[52:68] = np.eye(4).ravel()
        p = {"target-depth": np.full((size, size, 1), .95),
             "history-depth": np.full((size, size, 1), .93),
             "history-mask": np.zeros((size, size, 1))}
        _, depth, world, hand = gather_depth(p, c, (0, 0, size, size))
        self.assertEqual(world.sum(), 49)
        self.assertEqual(hand.sum(), 0)
        np.testing.assert_allclose(depth[world], .93)
        p["history-mask"][3, 3] = 255
        self.assertEqual(gather_depth(p, c, (0, 0, size, size))[2].sum(), 45)

    def test_native_mask_color_depth_same_pixel_alignment(self):
        mask = np.zeros((6, 6, 1))
        mask[2:4, 2:4] = 255
        color = np.ones((6, 6, 4)) * .5
        color[2:4, 2:4] = .75
        depth = np.ones((6, 6, 1)) * .95
        depth[2:4, 2:4] = .4
        r = native_boundary({"target-mask": mask, "target-color": color, "target-depth": depth})
        self.assertEqual(r["adjacent_mask_boundary_pairs"], 8)
        self.assertEqual(r["boundary_pairs_inside_closer_than_outside"], 8)
        self.assertEqual(r["boundary_pairs_rgb_jump_more_than_0_05"], 8)

    def test_background_gradient_does_not_infer_hand_color_support(self):
        mask = np.zeros((6, 6, 1))
        mask[2:4, 2:4] = 255
        color = np.full((6, 6, 4), .5)
        color[..., 0] += np.arange(6)[None, :] * .002
        color[2:4, 2:4] = .75
        depth = np.where(mask == 255, .4, .95)
        r = native_boundary({"target-mask": mask, "target-color": color, "target-depth": depth})
        self.assertNotIn("color_support_mask_intersection_over_union", r)
        self.assertEqual(r["boundary_pairs_rgb_jump_more_than_0_05"], 8)
        self.assertLess(r["unmasked_exact_modal_rgb_fraction"], 1)

    def test_shift_challenge_identifies_depth_conversion_on_nonplanar_grid(self):
        size = 64
        yy, xx = np.indices((size, size))
        depth = .95 + .001 * np.sin(xx * .3) + .002 * np.cos(yy * .2)
        c = np.zeros(128, np.float32)
        c[16:18] = size
        c[52:68] = np.eye(4).ravel()
        p = {"target-depth": depth[..., None], "history-depth": (1.625 * depth - .625)[..., None],
             "target-mask": np.zeros((size, size, 1)), "history-mask": np.zeros((size, size, 1))}
        r = shift_challenge(p, c, (0, 0, size, size), (20, 20, 20, 20))
        self.assertEqual(r["best_ordinary_fit_shift_xy"], [0, 0])
        self.assertEqual(r["identical_valid_world_pixels_all_candidates"], 400)
        self.assertLess(r["candidates"][0]["fit"]["ordinary"]["rms_all_raw_depth"], 1e-12)

    def test_erode_does_not_wrap_edges(self):
        mask = np.ones((7, 7), bool)
        self.assertEqual(erode(mask, 1).sum(), 25)
        self.assertEqual(erode(mask, 3).sum(), 1)


if __name__ == "__main__":
    unittest.main()
