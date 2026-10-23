import unittest

import numpy as np

from afw_sky_history_reject_audit import classify


class SkyHistoryRejectionTests(unittest.TestCase):
    def fixture(self, offset=0, current=1, history=1):
        width, height = 8, 8
        c = np.zeros(128, np.float32)
        c[16:18] = [width, height]
        matrix = np.eye(4, dtype=np.float32)
        matrix[2, 3] = offset
        c[52:68] = matrix.T.flatten()
        p = {
            'target-depth': np.full((height, width, 1), current, np.float32),
            'history-depth': np.full((height, width, 1), history, np.float32),
            'target-mask': np.zeros((height, width, 1), np.uint8),
            'history-mask': np.zeros((height, width, 1), np.uint8),
            'history-color': np.ones((height, width, 4), np.float32),
        }
        return p, c, (0, 0, width, height)

    def test_above_one_clear_depth_is_rejected_before_depth_tolerance(self):
        args = self.fixture(offset=2**-23)
        baseline = classify(*args)
        alternative = classify(*args, policy='sky_identity')
        self.assertFalse(baseline['accepted'].any())
        self.assertEqual(int(alternative['accepted'].sum()), 49)

    def test_below_one_clear_depth_can_fail_tolerance(self):
        args = self.fixture(offset=-2**-22)
        baseline = classify(*args)
        clamp = classify(*args, policy='sky_clamp')
        alternative = classify(*args, policy='sky_identity')
        self.assertFalse(baseline['accepted'].any())
        self.assertFalse(clamp['accepted'].any())
        self.assertEqual(int(alternative['accepted'].sum()), 49)

    def test_geometry_keeps_original_validation(self):
        args = self.fixture(offset=0, current=.5, history=.5001)
        baseline = classify(*args)
        alternative = classify(*args, policy='sky_identity')
        np.testing.assert_array_equal(baseline['accepted'], alternative['accepted'])
        args = self.fixture(offset=0, current=.5, history=.8)
        self.assertFalse(classify(*args, policy='sky_identity')['accepted'].any())

    def test_sky_cannot_borrow_foreground_or_hands(self):
        args = self.fixture(offset=2**-23, history=.9)
        self.assertFalse(classify(*args, policy='sky_identity')['accepted'].any())
        p, c, crop = self.fixture(offset=2**-23)
        p['history-mask'][:] = 255
        self.assertFalse(classify(p, c, crop, policy='sky_identity')['accepted'].any())
        p['history-mask'][:] = 0
        p['target-mask'][:] = 255
        self.assertFalse(classify(p, c, crop, policy='sky_identity')['accepted'].any())

    def test_source_footprint_outside_capture_is_unknown(self):
        p, c, crop = self.fixture()
        c[16:18] = [32, 32]
        crop = (10, 12, 8, 8)
        result = classify(p, c, crop, policy='sky_identity')
        self.assertEqual(int(result['interior'].sum()), 49)
        self.assertEqual(int(result['accepted'].sum()), 49)

    def test_bounded_clear_depth_rejects_gross_projection_even_matching_geometry(self):
        args = self.fixture(offset=-.02, history=.98)
        self.assertEqual(int(classify(*args)['accepted'].sum()), 49)
        self.assertFalse(classify(*args, policy='sky_bounded')['accepted'].any())
        for delta in (2**-22, -2**-22):
            self.assertEqual(int(classify(*self.fixture(offset=delta), policy='sky_bounded')['accepted'].sum()), 49)
        for delta in (2**-20, -2**-20):
            self.assertFalse(classify(*self.fixture(offset=delta), policy='sky_bounded')['accepted'].any())


if __name__ == '__main__':
    unittest.main()
