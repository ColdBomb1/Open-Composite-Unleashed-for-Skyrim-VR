import unittest
import numpy as np
from afw_terrain_offset_audit import undo_clip_z_offset


def projection(near=13., far=350000.):
    p = np.zeros((4, 4))
    p[0, 0], p[1, 1], p[2, 0], p[2, 1] = .85, 1.15, .21, -.12
    p[2, 2], p[3, 2], p[2, 3] = far/(far-near), -near*far/(far-near), 1.
    return p


class TerrainOffsetTests(unittest.TestCase):
    def test_inverts_shader_clip_offset_not_linear_depth_offset(self):
        p = projection()
        distance = np.geomspace(25, 30000, 101)
        normal = p[2, 2] + p[3, 2]/distance
        offset = normal + 5/distance
        np.testing.assert_allclose(undo_clip_z_offset(offset, p, 5), normal, atol=1e-14)

    def test_actual_viewport_range(self):
        p = projection(9.5, 80000)
        distance = np.array([20, 50, 1000])
        lo, hi = .02, .999998
        normal = lo+(hi-lo)*(p[2, 2]+p[3, 2]/distance)
        offset = normal+(hi-lo)*3/distance
        np.testing.assert_allclose(undo_clip_z_offset(offset, p, 3, lo, hi), normal, atol=1e-14)

    def test_unbiased_geometry_must_not_be_converted(self):
        p = projection()
        z = p[2, 2]+p[3, 2]/30
        self.assertGreater(abs(undo_clip_z_offset(z, p, 5)-z), .1)

    def test_identity_offset(self):
        z = np.array([0., .2, .9, 1.])
        np.testing.assert_allclose(undo_clip_z_offset(z, projection(), 0), z, atol=1e-14)

    def test_reject_singular_or_reversed_depth(self):
        p = projection()
        for offset in (-p[3, 2], 20, float('nan')):
            with self.assertRaises(ValueError):
                undo_clip_z_offset(np.array([.9]), p, offset)

    def test_reject_other_projection_or_viewport(self):
        for p in (np.eye(4), projection().T, np.full((4, 4), np.nan)):
            with self.assertRaises(ValueError):
                undo_clip_z_offset(np.array([.9]), p, 5)
        with self.assertRaises(ValueError):
            undo_clip_z_offset(np.array([.9]), projection(), 5, 1, 0)


if __name__ == "__main__":
    unittest.main()
