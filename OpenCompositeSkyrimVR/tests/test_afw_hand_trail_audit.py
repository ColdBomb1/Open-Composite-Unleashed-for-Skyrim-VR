import struct
import tempfile
import unittest
from pathlib import Path

import numpy as np

from afw_hand_trail_audit import HEADER, PLANES, audit


class HandTrailAuditTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="afw_hand_trail_audit_")
        self.root = Path(self.temp.name)
        self.w, self.h = 7, 5
        self.data, self.formats = {}, {}
        for name in PLANES:
            if "mask" in name:
                self.data[name] = np.zeros((self.h, self.w, 1), "u1"); self.formats[name] = 62
            elif "depth" in name:
                self.data[name] = np.full((self.h, self.w, 1), .5, "<f4"); self.formats[name] = 41
            elif "motion" in name:
                self.data[name] = np.zeros((self.h, self.w, 2), "<f2"); self.formats[name] = 34
            else:
                self.data[name] = np.full((self.h, self.w, 4), 50, "u1")
                self.data[name][..., 3] = 255; self.formats[name] = 28
        self.data["target-mask"][2, 3] = 255
        self.data["target-color"][2, 3] = [180, 130, 110, 255]
        self.data["after-native-hands"][2, 3] = [180, 130, 110, 255]
        self.data["after-history"][0, 0] = [0, 0, 0, 0]
        self.data["after-stereo"][0, 0] = [70, 70, 70, 255]
        self.data["after-native-hands"][0, 0] = [70, 70, 70, 255]
        self.blobs = {"frame-facts": struct.pack("<9Q", 1, 100, 101, 0, 0, 1, 1, 1000, 2000),
                      "pipeline-complete": struct.pack("<I", 1), "stereo-dispatched": struct.pack("<I", 1)}
        self.metadata = b"runtime=native_hands_v11\nreference=stage_provenance_NOT_full_native_goal\n"
        self.extra, self.layout_change = "", None
        self.write()

    def tearDown(self):
        self.temp.cleanup()

    def write(self):
        total = len(self.metadata) + sum(map(len, self.blobs.values()))
        layouts = []
        for name, array in self.data.items():
            fmt = self.formats[name]; bpp = array.shape[-1] * array.dtype.itemsize
            raw = array.tobytes(); total += len(raw)
            (self.root / (name + ".afw")).write_bytes(HEADER.pack(b"AFWTEX1\0", 1, 36, self.w, self.h, fmt, bpp, self.w*bpp) + raw)
            x = 4 if name == self.layout_change else 3
            layouts.append(f"plane={name} x={x} y=4 width={self.w} height={self.h} format={fmt} bpp={bpp} row_bytes={self.w*bpp} mapped_row_pitch={self.w*bpp} full_width=15 full_height=13")
        for name, raw in self.blobs.items():
            (self.root / (name + ".bin")).write_bytes(raw)
            layouts.append(f"blob={name} bytes={len(raw)}")
        (self.root / "metadata.txt").write_bytes(self.metadata)
        (self.root / "manifest.txt").write_text(f"format=AFWHandTrail1\nsample=0\neye=0\ngeneration=101\nfull_width=15\nfull_height=13\npayload_bytes={total}\nstatus=complete\nerror=\n" + "\n".join(layouts) + "\n" + self.extra)

    def test_valid_stage_report(self):
        r = audit(self.root)
        self.assertTrue(r["stage_invariants_pass"])
        self.assertFalse(r["native_world_goal"])
        self.assertFalse(r["quality_scored"])
        self.assertEqual(r["native_valid_tuple_pixels"], 1)
        self.assertEqual(r["stereo_newly_accepted_world_pixels"], 1)
        self.assertEqual(r["crop_xywh"], [3, 4, 7, 5])

    def test_bad_crop(self):
        self.layout_change = "other-color"; self.write()
        with self.assertRaisesRegex(ValueError, "crop/grid/origin"): audit(self.root)

    def test_missing_plane(self):
        self.data.pop("other-mask"); self.write()
        with self.assertRaisesRegex(ValueError, "missing required"): audit(self.root)

    def test_incomplete_and_stereo_flags(self):
        for flag in ("pipeline-complete", "stereo-dispatched"):
            with self.subTest(flag=flag):
                original = self.blobs[flag]; self.blobs[flag] = struct.pack("<I", 0); self.write()
                with self.assertRaisesRegex(ValueError, flag): audit(self.root)
                self.blobs[flag] = original

    def test_generation_and_eye(self):
        for facts, message in [((1, 99, 101, 0, 0, 1, 1, 1, 2), "generation"),
                               ((1, 100, 101, 1, 0, 1, 1, 1, 2), "eye/history")]:
            self.blobs["frame-facts"] = struct.pack("<9Q", *facts); self.write()
            with self.assertRaisesRegex(ValueError, message): audit(self.root)

    def test_bad_bitmask(self):
        self.data["history-mask"][0, 0] = 1; self.write()
        with self.assertRaisesRegex(ValueError, "bitmask"): audit(self.root)

    def test_io_error(self):
        self.extra = "io_error=1\n"; self.write()
        with self.assertRaisesRegex(ValueError, "failed manifest"): audit(self.root)

    def test_history_overwrite_detected(self):
        self.data["after-stereo"][1, 1, 0] = 99; self.write()
        r = audit(self.root)
        self.assertFalse(r["stage_invariants_pass"])
        self.assertEqual(r["accepted_history_overwritten_by_stereo_pixels"], 1)

    def test_stereo_overwrite_detected(self):
        self.data["after-native-hands"][0, 0, 0] = 99; self.write()
        self.assertEqual(audit(self.root)["accepted_stereo_overwritten_by_final_pixels"], 1)

    def test_native_tuple_regressions(self):
        for name, value in [("after-native-hands", 30), ("output-depth", .7), ("output-motion", .1)]:
            original = self.data[name].copy(); self.data[name][2, 3, 0] = value; self.write()
            self.assertEqual(audit(self.root)["native_tuple_mismatch_pixels"], 1)
            self.data[name] = original

    def test_invalid_native_inputs_not_claimed_copied(self):
        self.data["target-depth"][2, 3] = np.nan; self.write()
        r = audit(self.root)
        self.assertEqual(r["native_valid_tuple_pixels"], 0)
        self.assertEqual(r["native_invalid_input_pixels"], 1)
        self.assertEqual(r["native_tuple_mismatch_pixels"], 0)

    def test_stale_shifted_color_suspicious_even_when_native_copy_passes(self):
        self.data["history-mask"][2, 2] = 255
        self.data["history-color"][2, 2] = [180, 130, 110, 255]
        self.data["target-color"] = self.data["history-color"].copy()
        # Fresh geometry moved right; color did not. Native copy faithfully
        # writes the stale background at the new hand's position.
        self.data["history-depth"][2, 2] = .2
        self.data["target-depth"][2, 3] = .2
        self.data["output-depth"][2, 3] = .2
        self.data["after-native-hands"][2, 3] = self.data["target-color"][2, 3]
        self.write()
        r = audit(self.root); provenance = r["color_geometry_provenance"]
        self.assertTrue(r["stage_invariants_pass"])
        self.assertTrue(provenance["suspicious"])
        self.assertFalse(provenance["freshness_proven"])
        self.assertEqual(provenance["mask_symmetric_difference_pixels"], 2)
        self.assertEqual(provenance["scopes"]["hand_union"]["exact_rgb_fraction"], 1)
        self.assertEqual(provenance["scopes"]["hand_union"]["depth_changed_above_two_d24_steps_pixels"], 2)

    def test_stationary_identical_color_is_not_automatically_invalid(self):
        self.data["history-mask"] = self.data["target-mask"].copy()
        self.data["history-color"] = self.data["target-color"].copy()
        self.write()
        r = audit(self.root); provenance = r["color_geometry_provenance"]
        self.assertTrue(r["stage_invariants_pass"])
        self.assertFalse(provenance["suspicious"])
        self.assertFalse(provenance["freshness_proven"])
        self.assertEqual(provenance["status"], "freshness_unknown_static_compatible")
        self.assertEqual(provenance["mask_intersection_over_union"], 1)

    def test_changed_current_hand_color_does_not_prove_freshness(self):
        self.data["history-mask"][2, 2] = 255
        self.data["history-color"][2, 2] = [180, 130, 110, 255]
        self.data["history-depth"][2, 2] = .2
        self.data["target-depth"][2, 3] = .2
        self.data["output-depth"][2, 3] = .2
        self.write()
        r = audit(self.root); provenance = r["color_geometry_provenance"]
        self.assertTrue(r["stage_invariants_pass"])
        self.assertFalse(provenance["suspicious"])
        self.assertFalse(provenance["freshness_proven"])
        self.assertEqual(provenance["status"], "freshness_unknown_no_stale_color_signature")
        self.assertEqual(provenance["scopes"]["history_hand"]["exact_rgb_pixels"], 0)

    def test_empty_hand_coverage_is_unobserved_not_static_verified(self):
        self.data["target-mask"][:] = 0
        self.write()
        provenance = audit(self.root)["color_geometry_provenance"]
        self.assertEqual(provenance["status"], "freshness_unknown_missing_hand_coverage")
        self.assertIsNone(provenance["scopes"]["history_hand"]["exact_rgb_fraction"])
        self.assertIsNone(provenance["mask_intersection_over_union"])
        self.assertFalse(provenance["suspicious"])


if __name__ == "__main__":
    unittest.main()
