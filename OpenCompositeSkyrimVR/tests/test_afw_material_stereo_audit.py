import unittest
import numpy as np

from afw_material_stereo_audit import (unproject, project, pixel_grid,
    correspondence, gather, decode_normal, encode_normal)


def cameras():
    cb = np.zeros((87, 4), dtype=float)
    for eye in (0, 1):
        # Column-vector perspective, ordinary 0..1 depth, differing frustum center.
        p = np.array([[1.2, 0, .15 if eye == 0 else -.12, 0],
                      [0, 1.3, -.05, 0], [0, 0, 1.01, -.101], [0, 0, 1, 0]])
        cb[eye*4:eye*4+4] = np.eye(4)
        cb[16+eye*4:20+eye*4] = p
        cb[64+eye*4:68+eye*4] = np.linalg.inv(p)
        cb[56+eye*4:60+eye*4] = np.eye(4)
    cb[80, 0], cb[81, 0] = -.15, .15
    cb[86] = 1
    return cb


class StereoAuditTests(unittest.TestCase):
    def test_column_projection_roundtrip(self):
        cb = cameras()
        uv = np.array([[[.1, .9], [.8, .3]]])
        z = np.array([[.2, .97]])
        for eye in (0, 1):
            points = unproject(uv, z, cb[64+4*eye:68+4*eye])
            actual_uv, actual_z, clip_w = project(points, cb[16+4*eye:20+4*eye])
            np.testing.assert_allclose(actual_uv, uv, atol=1e-14)
            np.testing.assert_allclose(actual_z, z, atol=1e-14)
            self.assertTrue((clip_w > 0).all())

    def test_doublewide_crop_pixel_centers(self):
        for eye in (0, 1):
            uv = pixel_grid((eye*64+17, 7, eye*64+21, 10), (64, 48), eye)
            np.testing.assert_allclose(uv[0, 0], [17.5/64, 7.5/48])
            np.testing.assert_allclose(uv[-1, -1], [20.5/64, 9.5/48])

    def test_origin_conversion_analytical_both_eyes(self):
        cb = cameras()
        z = 1.01-.101/5
        target_uv = np.array([[[.5, .5]]])
        for eye in (0, 1):
            source = 1-eye
            target_p = cb[16+eye*4:20+eye*4]
            source_p = cb[16+source*4:20+source*4]
            dx = (source_p[0, 2]-target_p[0, 2] + 1.2*(cb[80+eye, 0]-cb[80+source, 0])/5)*.5
            mapping = correspondence(target_uv, np.array([[z]]), np.full((48, 64), z), cb, (64, 48), eye)
            np.testing.assert_allclose(mapping["xy"][0, 0], (target_uv[0, 0]+[dx, 0])*[64, 48]-.5)
            self.assertTrue(mapping["in_eye"].all())
            self.assertLess(mapping["reciprocal_px"][0, 0], .71)
            self.assertLess(abs(mapping["depth_relative"][0, 0]), 1e-12)

    def run_gather(self, eye=0, source_depth=None, crop=None, tolerance=.01):
        cb = cameras()
        source = 1-eye
        z = 1.01-.101/5
        rect = (eye*64+24, 14, eye*64+40, 30)
        uv = pixel_grid(rect, (64, 48), eye)
        if source_depth is None:
            source_depth = np.full((48, 64), z)
        mapping = correspondence(uv, np.full((16, 16), z), source_depth, cb, (64, 48), eye)
        if crop is None:
            crop = (source*64, 0, source*64+64, 48)
        x0, y0, x1, y1 = crop
        full_uv = pixel_grid((source*64, 0, source*64+64, 48), (64, 48), source)
        texture = full_uv[y0:y1, x0-source*64:x1-source*64]
        source_crop_depth = source_depth[y0:y1, x0-source*64:x1-source*64]
        color, weight = gather(texture, source_crop_depth, mapping, crop, (64, 48), source, cb, uv, eye, tolerance=tolerance)
        return color, weight, mapping

    def test_bilinear_ramp_no_blur_or_offset(self):
        for eye in (0, 1):
            color, weight, mapping = self.run_gather(eye)
            np.testing.assert_allclose(weight, 1, atol=1e-12)
            np.testing.assert_allclose(color, (mapping["xy"]+.5)/[64, 48], atol=1e-12)

    def test_crop_boundary_not_clamped_to_valid_color(self):
        color, weight, _ = self.run_gather(crop=(64, 0, 68, 4))
        self.assertEqual(np.count_nonzero(weight), 0)
        self.assertEqual(np.count_nonzero(color), 0)

    def test_occluding_foreground_rejected(self):
        color, weight, _ = self.run_gather(source_depth=np.full((48, 64), 1.01-.101/2))
        self.assertEqual(np.count_nonzero(weight), 0)
        self.assertEqual(np.count_nonzero(color), 0)

    def test_clear_depth_rejected(self):
        _, weight, _ = self.run_gather(source_depth=np.ones((48, 64)))
        self.assertEqual(np.count_nonzero(weight), 0)

    def test_finite_eye_bounds_and_behind_camera(self):
        cb = cameras()
        uv = np.array([[[-1., .5], [2., .5]]])
        result = correspondence(uv, np.full((1, 2), .99), np.full((48, 64), .99), cb, (64, 48), 0)
        self.assertFalse(result["in_eye"].any())
        _, _, w = project(np.array([[[0, 0, -1.]]]), cb[16:20])
        self.assertLess(w.item(), 0)

    def test_normal_roundtrip_and_basis_rotation(self):
        normals = np.random.default_rng(23).normal(size=(1000, 3))
        normals /= np.linalg.norm(normals, axis=-1, keepdims=True)
        np.testing.assert_allclose(decode_normal(encode_normal(normals)), normals, atol=1e-12)
        theta = np.pi/3
        rotation = np.array([[np.cos(theta), 0, np.sin(theta)], [0, 1, 0], [-np.sin(theta), 0, np.cos(theta)]])
        transformed = decode_normal(encode_normal(normals)) @ rotation.T
        np.testing.assert_allclose(decode_normal(encode_normal(transformed)), normals @ rotation.T, atol=1e-12)


if __name__ == "__main__":
    unittest.main()
