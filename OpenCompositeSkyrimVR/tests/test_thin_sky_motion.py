"""Semantic checks for the offline sky-only experiment, not GPU validation."""
import unittest
import numpy as np
from prepare_branch_motion_replay import dilate
from probe_thin_sky_motion import sky_extend, sky_extend_sparse


class SkyMotionTests(unittest.TestCase):
    def test_sparse_matches_full_reference_including_clamps_and_ties(self):
        rng = np.random.default_rng(13)
        for shape in [(1, 1), (2, 3), (29, 37)]:
            depth = rng.choice(np.array([1., .8, .7], dtype='f4'), size=shape,
                               p=[.97, .02, .01])
            motion = rng.normal(size=(*shape, 2)).astype('f2')
            tight = dilate(depth, motion, 1)
            for radius in [2, 3, 4]:
                np.testing.assert_array_equal(sky_extend(depth, motion, radius),
                    sky_extend_sparse(depth, motion, radius, tight))

    def test_no_sky_preserves_npc_ground_motion_exactly(self):
        rng = np.random.default_rng(7)
        depth = rng.uniform(.5, .999, (20, 30)).astype('f4')
        motion = rng.normal(size=(20, 30, 2)).astype('f2')
        tight = dilate(depth, motion, 1)
        np.testing.assert_array_equal(tight, sky_extend_sparse(depth, motion, 4, tight))

    def test_adds_motion_only_outside_existing_coverage(self):
        depth = np.ones((15, 15), dtype='f4')
        depth[7, 7] = .8
        motion = np.zeros((15, 15, 2), dtype='f2')
        motion[7, 7] = [-.1, .2]
        tight = dilate(depth, motion, 1)
        extended = sky_extend_sparse(depth, motion, 4, tight)
        np.testing.assert_array_equal(extended[6:9, 6:9], tight[6:9, 6:9])
        np.testing.assert_array_equal(extended[3:12, 3:12],
            np.broadcast_to(motion[7, 7], (9, 9, 2)))
        np.testing.assert_array_equal(extended[:3], tight[:3])
        all_sky = np.ones_like(depth)
        np.testing.assert_array_equal(motion, sky_extend_sparse(all_sky, motion, 4, motion))


if __name__ == '__main__':
    unittest.main()
