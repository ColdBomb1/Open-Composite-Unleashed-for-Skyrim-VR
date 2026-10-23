import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

from afw_native_player_probe_audit import decode_unsigned_float, decode_r11g11b10, srgb_preview, layer_audit, same_stage_audit


class RawFormatTests(unittest.TestCase):
    def test_unsigned_components(self):
        for mantissa_bits in (5, 6):
            with self.subTest(mantissa_bits=mantissa_bits):
                m = 1 << mantissa_bits
                bits = np.array([0, 1, m, 15 * m, 16 * m + m // 2, 31 * m - 1,
                                 31 * m, 31 * m + 1], dtype=np.uint32)
                decoded = decode_unsigned_float(bits, mantissa_bits)
                np.testing.assert_array_equal(decoded[:6], [0, 2 ** (-14 - mantissa_bits),
                    2 ** -14, 1, 3, (2 - 1 / m) * 2 ** 15])
                self.assertTrue(np.isposinf(decoded[6]))
                self.assertTrue(np.isnan(decoded[7]))

    def test_channel_packing(self):
        packed = np.array([(15 << 6) | ((16 << 6) << 11) | ((17 << 5) << 22)], dtype=np.uint32)
        np.testing.assert_array_equal(decode_r11g11b10(packed), [[1, 2, 4]])
        np.testing.assert_array_equal(decode_r11g11b10(np.zeros((2, 3), np.uint32)), np.zeros((2, 3, 3)))

    def test_preview_is_explicitly_clipped(self):
        np.testing.assert_array_equal(srgb_preview(np.array([0, 1, 4, np.nan, np.inf, -1])),
                                      [0, 255, 255, 0, 255, 0])

    def test_depth_reference_uses_correct_eye(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            depth = np.array([[0x400000, 0xffffff, 0x800000, 0xffffff]], dtype="<u4")
            depth.tofile(root / "sample-0-player-depth.bin")
            for eye in (0, 1):
                native = (depth[:, eye * 2:eye * 2 + 2].astype(np.float64) / 0xffffff).astype("<f4")
                native.tofile(root / "sample-0-reference-real-eye-depth.bin")
                meta = {"real_eye": str(eye), "player-depth": "4,1,44,4",
                        "reference-real-eye-depth": "2,1,41,4"}
                result = layer_audit(root, "sample-0", meta, root)["real_eye_depth"]
                self.assertEqual(result["covered_pixels"], 1)
                self.assertLess(result["max_abs"], 3e-8)

    def test_empty_depth_is_not_reported_as_perfect_match(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            np.full((1, 4), 0xffffff, "<u4").tofile(root / "sample-0-player-depth.bin")
            np.zeros((1, 2), "<f4").tofile(root / "sample-0-reference-real-eye-depth.bin")
            meta = {"real_eye": "0", "player-depth": "4,1,44,4",
                    "reference-real-eye-depth": "2,1,41,4"}
            result = layer_audit(root, "sample-0", meta, root)["real_eye_depth"]
            self.assertEqual(result["covered_pixels"], 0)
            self.assertNotIn("fraction_below_1e_5", result)

    def test_same_stage_color_motion_and_occlusion(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            depth = np.array([[0x400000, 0xffffff, 0x800000, 0x800000]], dtype="<u4")
            depth.tofile(root / "sample-0-player-depth.bin")
            # Right-eye first pixel agrees, second is occluded by nearer world.
            native_depth = depth.copy(); native_depth[0, 3] = 0x400000
            native_depth.tofile(root / "sample-0-same-stage-main-depth.bin")
            color = np.array([[[1, 2, 3, 255], [0, 0, 0, 0], [4, 5, 6, 255], [7, 8, 9, 255]]], "u1")
            color.tofile(root / "sample-0-player-mrt0.bin")
            native_color = color[:, 2:].copy(); native_color[0, 0, 0] += 1; native_color[0, 1] = 0
            native_color.tofile(root / "sample-0-same-stage-real-eye-mrt0.bin")
            motion = np.array([[[0, 0], [0, 0], [.125, -.25], [.5, .5]]], "<f2")
            motion.tofile(root / "sample-0-player-mrt1.bin")
            motion[:, 2:].copy().tofile(root / "sample-0-same-stage-real-eye-mrt1.bin")
            meta = {"real_eye": "1", "same_stage_eye": "1", "same_stage_draw": "12", "accepted": "12",
                    "same_stage_ready": "1", "same_stage_color_index": "0", "same_stage_motion_index": "1",
                    "player-depth": "4,1,44,4", "same-stage-main-depth": "4,1,44,4",
                    "player-mrt0": "4,1,28,4", "same-stage-real-eye-mrt0": "2,1,28,4",
                    "player-mrt1": "4,1,34,4", "same-stage-real-eye-mrt1": "2,1,34,4"}
            result = same_stage_audit(root, "sample-0", meta)
            self.assertEqual(result["native_depth_closer"], 1)
            self.assertEqual(result["depth_agree_within_one_D24_unit"], 1)
            self.assertEqual(result["color"]["byte_identical_fraction"], 0)
            self.assertAlmostEqual(result["color"]["max_abs_channels"][0], 1 / 255, places=7)
            self.assertEqual(result["raw_motion"]["byte_identical_fraction"], 1)
            meta["same_stage_eye"] = "0"
            with self.assertRaises(AssertionError):
                same_stage_audit(root, "sample-0", meta)
            meta["same_stage_eye"] = "1"; meta["same_stage_draw"] = "11"
            with self.assertRaises(AssertionError):
                same_stage_audit(root, "sample-0", meta)

    def test_missing_stage_does_not_invent_comparison(self):
        self.assertFalse(same_stage_audit(Path("."), "sample-0", {"same_stage_ready": "0"})["available"])


if __name__ == "__main__":
    unittest.main()
