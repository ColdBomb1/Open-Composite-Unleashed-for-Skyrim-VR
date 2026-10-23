import unittest
import numpy as np
from analyze_afw_source_evidence import unpack_hdr, finite_mean


class PackedHDRTests(unittest.TestCase):
    def test_normal_values_match_hardware_fixture_clear(self):
        bits = np.array([0x340 | (0x380 << 11) | (0x1d0 << 22)], dtype=np.uint32)
        np.testing.assert_array_equal(unpack_hdr(bits), [[.25, .5, .75]])

    def test_zero_subnormal_and_nonfinite(self):
        bits = np.array([0, 1 | (1 << 11) | (1 << 22), 0x7c0 | (0x7c1 << 11) | (0x3e0 << 22)], dtype=np.uint32)
        values = unpack_hdr(bits)
        np.testing.assert_array_equal(values[0], [0, 0, 0])
        np.testing.assert_array_equal(values[1], [2**-20, 2**-20, 2**-19])
        self.assertTrue(np.isinf(values[2, 0]) and np.isnan(values[2, 1]) and np.isinf(values[2, 2]))
        self.assertEqual(finite_mean(np.array([1, np.nan, 3, np.inf])), 2)
        self.assertIsNone(finite_mean(np.array([np.nan])))


if __name__ == '__main__':
    unittest.main()
