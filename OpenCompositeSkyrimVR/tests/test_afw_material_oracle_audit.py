import unittest
import tempfile
from pathlib import Path
import numpy as np
from afw_material_oracle_audit import decode, unsigned_float, camera_report, metadata


class MaterialAuditTests(unittest.TestCase):
    def test_candidate_roles_are_not_native_goals(self):
        values = dict(material_oracle_version="1", bundle_complete="1", production_input="0",
                      candidate_player_materials="1", source_eye="0", native_eye_bits="1",
                      full_world_color_frames_limit="0",
                      reference="skipped_world_native_player_candidate_NOT_native_goal")
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "sample.txt"
            def save(v):
                path.write_text("".join(f"{k}={value}\n" for k, value in v.items()))
            save(values)
            with self.assertRaises(ValueError):
                metadata(path)
            self.assertEqual(metadata(path, allow_candidate=True)["native_eye_bits"], "1")
            for key, bad in (("native_eye_bits", "3"), ("source_eye", "2"), ("bundle_complete", "0"),
                             ("full_world_color_frames_limit", "2"), ("reference", "native_goal")):
                save(dict(values, **{key: bad}))
                with self.assertRaises(ValueError):
                    metadata(path, allow_candidate=True)

    def test_r11g11b10(self):
        packed = np.array([960 | (960 << 11) | (480 << 22)], dtype="<u4")
        np.testing.assert_array_equal(decode(packed.tobytes(), 1, 1, 26), np.ones((1, 1, 3)))

    def test_packed_unorm(self):
        packed = np.array([1023 | (512 << 10) | (3 << 30)], dtype="<u4")
        np.testing.assert_allclose(decode(packed.tobytes(), 1, 1, 24), [[[1, 512/1023, 0, 1]]])
        for alpha in range(4):
            packed = np.array([alpha << 30], dtype="<u4")
            self.assertEqual(decode(packed.tobytes(), 1, 1, 24)[0, 0, 3], alpha / 3)

    def test_bgra(self):
        np.testing.assert_allclose(decode(bytes([255, 0, 64, 255]), 1, 1, 87), [[[64/255, 0, 1, 1]]])

    def test_depth_stencil(self):
        packed = np.array([0xffffff | (23 << 24)], dtype="<u4")
        np.testing.assert_array_equal(decode(packed.tobytes(), 1, 1, 44), np.ones((1, 1, 1)))

    def test_float_specials(self):
        v = unsigned_float(np.array([0, 1, 31 << 6, (31 << 6) | 1], dtype="<u4"), 6)
        self.assertEqual(v[0], 0)
        self.assertEqual(v[1], 2.0**-20)
        self.assertTrue(np.isinf(v[2]))
        self.assertTrue(np.isnan(v[3]))

    def test_range_and_inverse(self):
        cb = np.zeros((103, 4), dtype="<f4")
        for eye in (0, 1):
            cb[32+eye*4:36+eye*4] = np.eye(4)
            cb[80+eye*4:84+eye*4] = np.eye(4)
        report = camera_report({"cs-b12_range": "16,87"}, {"cs-b12": cb.tobytes()})
        self.assertEqual([e["vp_inverse_max_residual"] for e in report["eyes"]], [0, 0])
        with self.assertRaises(ValueError):
            camera_report({"cs-b12_range": "17,87"}, {"cs-b12": cb.tobytes()})


if __name__ == "__main__":
    unittest.main()
