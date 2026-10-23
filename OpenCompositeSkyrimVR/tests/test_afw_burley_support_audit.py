import unittest
import numpy as np
from afw_burley_support_audit import pcg3d, components, sample_addresses


class BurleySupportTests(unittest.TestCase):
    def test_pcg_scalar_uint32_reference(self):
        def scalar(values):
            x, y, z = [(int(v)*1664525+1013904223) & 0xffffffff for v in values]
            x = (x+y*z) & 0xffffffff
            y = (y+z*x) & 0xffffffff
            z = (z+x*y) & 0xffffffff
            x, y, z = x^(x>>16), y^(y>>16), z^(z>>16)
            x = (x+y*z) & 0xffffffff
            y = (y+z*x) & 0xffffffff
            z = (z+x*y) & 0xffffffff
            return [x, y, z]
        values = np.random.default_rng(4).integers(0, 2**32, (1000, 3), dtype=np.uint32)
        np.testing.assert_array_equal(pcg3d(values), np.array([scalar(x) for x in values], dtype=np.uint32))

    def test_components_are_not_dilated(self):
        mask = np.array([[1, 0, 0], [1, 0, 1], [0, 1, 1]], dtype=bool)
        labels, parts = components(mask)
        self.assertEqual(sorted(p["pixels"] for p in parts), [2, 3])
        np.testing.assert_array_equal(labels != 0, mask)
        self.assertNotEqual(labels[0, 0], labels[1, 2])

    def test_source_addresses_stay_global_and_repeat(self):
        xy = np.array([[80, 35], [90, 45]], dtype=np.uint32)
        args = (xy, np.array([.8, .9], dtype=np.float32), np.ones(2, dtype=np.float32),
                np.ones(2, dtype=np.float32), np.full(2, 2.67, dtype=np.float32),
                np.float32(90), 16, np.array([100, 1, 99, 100], dtype=np.float32),
                np.array([128, 64], dtype=np.float32), 54, 1)
        first = list(sample_addresses(*args))
        second = list(sample_addresses(*args))
        self.assertEqual(len(first), 16)
        for a, b in zip(first, second):
            np.testing.assert_array_equal(a[0], b[0])
            self.assertTrue(a[1].all())
            self.assertTrue((a[0][:, 0] >= 64).all())
            self.assertTrue(np.isfinite(a[2]).all())


if __name__ == "__main__":
    unittest.main()
