import contextlib
import io
import json
import struct
import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

from afw_hand_trail_audit import HEADER, PLANES, load
from afw_world_stage_audit import LABELS, PALETTE, audit, classify, main, rgb_delta


class WorldStageTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="afw_world_stage_")
        self.root = Path(self.temp.name) / "sample-0-eye-0"
        self.root.mkdir()
        self.w, self.h, self.eye = 4, 2, 0
        self.data, self.formats = {}, {}
        for name in PLANES:
            if "mask" in name:
                self.data[name] = np.zeros((self.h, self.w, 1), "u1")
                self.formats[name] = 62
            elif "depth" in name:
                self.data[name] = np.full((self.h, self.w, 1), .5, "<f4")
                self.formats[name] = 41
            elif "motion" in name:
                self.data[name] = np.zeros((self.h, self.w, 2), "<f2")
                self.formats[name] = 34
            else:
                self.data[name] = np.full((self.h, self.w, 4), 50, "u1")
                self.data[name][..., 3] = 255
                self.formats[name] = 28
        # Row 0: history, other, native, spatial/unresolved.
        # Row 1: history, other (same RGB!), history, spatial black/unresolved.
        for y, x in ((0, 1), (0, 2), (0, 3), (1, 1), (1, 3)):
            self.data["after-history"][y, x, 3] = 0
        for y, x in ((0, 2), (0, 3), (1, 3)):
            self.data["after-stereo"][y, x, 3] = 0
        self.data["after-stereo"][0, 1, :3] = 80
        self.data["after-native-hands"][0, 1, :3] = 80
        self.data["target-mask"][0, 2] = 255
        self.data["target-color"][0, 2] = (200, 100, 80, 255)
        self.data["after-native-hands"][0, 2] = (200, 100, 80, 255)
        self.data["after-native-hands"][0, 3, :3] = 130
        self.data["after-native-hands"][1, 3, :3] = 0
        self.data["history-mask"][1, 1] = 255
        self.data["target-depth"][1, 1] = 1
        warp = np.zeros(128, "<f4")
        stereo = np.zeros(128, "<f4")
        warp[16:18] = stereo[16:18] = (15, 13)
        warp[126:128] = 1
        stereo[31] = 1
        self.blobs = {"frame-facts": struct.pack("<9Q", 1, 100, 101, 0, 0, 1, 1, 1000, 2000),
                      "pipeline-complete": struct.pack("<I", 1), "stereo-dispatched": struct.pack("<I", 1),
                      "warp-constants": warp.tobytes(), "stereo-constants": stereo.tobytes(),
                      "warp-shader": b"synthetic shader identity, not a semantic proof",
                      "stereo-shader": b"synthetic stereo identity"}
        self.metadata = b"runtime=native_hands_v11\nreference=stage_provenance_NOT_full_native_goal\n"
        self.extra, self.layout_change = "", None
        self.write()

    def tearDown(self):
        self.temp.cleanup()

    def write(self):
        total = len(self.metadata) + sum(map(len, self.blobs.values()))
        lines = []
        for name, array in self.data.items():
            fmt, bpp = self.formats[name], array.shape[-1] * array.dtype.itemsize
            raw = array.tobytes()
            total += len(raw)
            (self.root / (name + ".afw")).write_bytes(
                HEADER.pack(b"AFWTEX1\0", 1, 36, self.w, self.h, fmt, bpp, self.w*bpp) + raw)
            x = 4 if name == self.layout_change else 3
            lines.append(f"plane={name} x={x} y=4 width={self.w} height={self.h} format={fmt} bpp={bpp} "
                         f"row_bytes={self.w*bpp} mapped_row_pitch={self.w*bpp} full_width=15 full_height=13")
        for name, raw in self.blobs.items():
            (self.root / (name + ".bin")).write_bytes(raw)
            lines.append(f"blob={name} bytes={len(raw)}")
        (self.root / "metadata.txt").write_bytes(self.metadata)
        (self.root / "manifest.txt").write_text(
            f"format=AFWHandTrail1\nsample=0\neye={self.eye}\ngeneration=101\nfull_width=15\nfull_height=13\n"
            f"payload_bytes={total}\nstatus=complete\nerror=\n" + "\n".join(lines) + "\n" + self.extra,
            encoding="utf-8")

    def test_mutually_exclusive_routes(self):
        r = audit(self.root)
        self.assertTrue(r["stage_invariants_pass"])
        self.assertEqual(r["routes"], dict(zip(LABELS, (2, 3, 2, 1, 0))))
        self.assertEqual(sum(r["routes"].values()), 8)
        self.assertEqual(sum(r["route_fractions"].values()), 1)
        self.assertEqual(r["native_valid_input_tuple_pixels"], 1)
        self.assertEqual(r["crop_xywh"], [3, 4, 4, 2])
        self.assertEqual(r["observed_stereo_new_coverage_pixels"], 2)

    def test_same_rgb_still_other_eye_ownership(self):
        r = audit(self.root)
        other = r["same_pixel_stage_rgb_deltas"]["history_to_stereo"]["by_final_route"]["opposite_eye_fill"]
        self.assertEqual(other["pixels"], 2)
        self.assertEqual(other["changed_rgb_pixels"], 1)
        self.assertAlmostEqual(other["max_abs_rgb"], 30 / 255)
        self.assertEqual(r["routes"]["opposite_eye_fill"], 2)

    def test_black_final_does_not_claim_unresolved_or_exact_donor(self):
        r = audit(self.root)
        self.assertEqual(r["routes"]["spatial_fill_or_unresolved"], 2)
        self.assertFalse(r["donor_coordinates_certified"])
        self.assertFalse(r["native_world_goal"])
        self.assertFalse(r["quality_scored"])
        self.assertFalse(r["input_native_shading_freshness_proven"])
        self.assertEqual(r["detailed_history_rejection"], "not_inferred_from_stage_alpha")

    def test_native_overwrites_other_without_violation(self):
        self.data["after-stereo"][0, 2, 3] = 255
        self.write()
        r = audit(self.root)
        self.assertTrue(r["stage_invariants_pass"])
        self.assertEqual(r["routes"]["native_current_tuple"], 1)
        self.assertEqual(r["observed_stereo_new_coverage_pixels"], 3)

    def test_history_current_mask_contradiction_is_not_hidden(self):
        self.data["after-history"][0, 2] = self.data["after-stereo"][0, 2] = (50, 50, 50, 255)
        self.write()
        r = audit(self.root)
        self.assertEqual(r["routes"]["native_current_tuple"], 0)
        self.assertEqual(r["routes"]["invariant_violation"], 1)
        self.assertEqual(r["invariant_violation_counts_nonexclusive"]["history_accepted_inside_current_mask"], 1)

    def test_invalid_native_tuple_routes_to_existing_stereo(self):
        originals = {k: a.copy() for k, a in self.data.items()}
        cases = (("target-depth", 0, np.nan), ("target-depth", 0, 1),
                 ("target-depth", 0, -1), ("target-motion", 0, np.inf))
        for name, channel, value in cases:
            with self.subTest(name=name, value=value):
                self.data = {k: a.copy() for k, a in originals.items()}
                self.data[name][0, 2, channel] = value
                self.data["after-stereo"][0, 2] = (50, 50, 50, 255)
                self.data["after-native-hands"][0, 2] = (50, 50, 50, 255)
                self.write()
                r = audit(self.root)
                self.assertTrue(r["stage_invariants_pass"])
                self.assertEqual(r["native_valid_input_tuple_pixels"], 0)
                self.assertEqual(r["native_invalid_input_pixels"], 1)
                self.assertEqual(r["routes"]["opposite_eye_fill"], 3)

    def test_nonfinite_native_color_alpha_also_invalid(self):
        self.data["target-color"] = self.data["target-color"].astype("<f4") / 255
        self.data["target-color"][0, 2, 3] = np.nan
        self.formats["target-color"] = 2
        self.data["after-native-hands"][0, 2] = (0, 0, 0, 255)
        self.write()
        r = audit(self.root)
        self.assertTrue(r["stage_invariants_pass"])
        self.assertEqual(r["native_invalid_input_pixels"], 1)
        self.assertEqual(r["routes"]["spatial_fill_or_unresolved"], 3)

    def test_native_mismatch_colors_depth_motion_alpha(self):
        for name, channel, value in (("after-native-hands", 0, 40), ("after-native-hands", 3, 0),
                                     ("output-depth", 0, .7), ("output-motion", 0, .1)):
            with self.subTest(name=name, channel=channel):
                original = self.data[name].copy()
                self.data[name][0, 2, channel] = value
                self.write()
                r = audit(self.root)
                self.assertFalse(r["stage_invariants_pass"])
                self.assertEqual(r["routes"]["invariant_violation"], 1)
                self.assertEqual(r["invariant_violation_counts_nonexclusive"]["native_tuple_mismatch"], 1)
                self.data[name] = original

    def test_native_storage_quantization(self):
        self.data["target-color"] = self.data["target-color"].astype("<f4") / 255
        self.data["target-color"][0, 2, :3] = (-.1, .4, 1.1)
        self.formats["target-color"] = 2
        self.data["after-native-hands"][0, 2, :3] = (0, 102, 255)
        self.write()
        self.assertTrue(audit(self.root)["stage_invariants_pass"])

    def test_protected_history_rgb_and_alpha_loss(self):
        for value in ((90, 50, 50, 255), (50, 50, 50, 0)):
            self.data["after-stereo"][0, 0] = value
            self.write()
            r = audit(self.root)
            self.assertEqual(r["routes"]["invariant_violation"], 1)
            self.assertEqual(r["invariant_violation_counts_nonexclusive"]["accepted_history_overwritten_by_stereo"], 1)

    def test_protected_stereo_rgb_and_alpha_loss(self):
        for value in ((90, 80, 80, 255), (80, 80, 80, 0)):
            self.data["after-native-hands"][0, 1] = value
            self.write()
            r = audit(self.root)
            self.assertEqual(r["routes"]["invariant_violation"], 1)
            self.assertEqual(r["invariant_violation_counts_nonexclusive"]["accepted_stereo_overwritten_by_final"], 1)

    def test_final_alpha_zero_not_claimed_spatial_success(self):
        self.data["after-native-hands"][0, 3, 3] = 0
        self.write()
        r = audit(self.root)
        self.assertEqual(r["routes"]["spatial_fill_or_unresolved"], 1)
        self.assertEqual(r["routes"]["invariant_violation"], 1)

    def test_scopes_and_empty_regions(self):
        r = audit(self.root)
        self.assertEqual(r["scopes"]["previous_hand_only"]["routes"]["opposite_eye_fill"], 1)
        self.assertEqual(r["scopes"]["unmasked_target_clear_depth"]["routes"]["opposite_eye_fill"], 1)
        self.data["target-mask"][:] = 0
        self.write()
        r = audit(self.root)
        self.assertEqual(r["scopes"]["current_mask"]["pixels"], 0)
        empty = r["same_pixel_stage_rgb_deltas"]["stereo_to_final"]["by_final_route"]["native_current_tuple"]
        self.assertIsNone(empty["mean_abs_rgb"])
        self.assertIsNone(empty["max_abs_rgb"])

    def test_both_parities_not_inferred_from_folder(self):
        self.eye = 1
        self.blobs["frame-facts"] = struct.pack("<9Q", 1, 100, 101, 1, 1, 0, 1, 1000, 2000)
        self.write()
        r = audit(self.root)
        self.assertEqual(r["eye"], 1)
        self.assertTrue(r["stage_invariants_pass"])

    def test_wrong_generation_or_eye_rejected(self):
        for facts in ((1, 99, 101, 0, 0, 1, 1, 1, 2), (1, 100, 101, 1, 0, 1, 1, 1, 2)):
            self.blobs["frame-facts"] = struct.pack("<9Q", *facts)
            self.write()
            with self.assertRaises(ValueError):
                audit(self.root)

    def test_false_pipeline_or_stereo_flag_rejected(self):
        for name in ("pipeline-complete", "stereo-dispatched"):
            original = self.blobs[name]
            self.blobs[name] = struct.pack("<I", 0)
            self.write()
            with self.assertRaisesRegex(ValueError, name):
                audit(self.root)
            self.blobs[name] = original

    def test_history_first_mode_checked(self):
        for name, index, value in (("warp-constants", 126, 0), ("warp-constants", 127, 0),
                                    ("warp-constants", 31, 10), ("warp-constants", 31, np.nan),
                                    ("stereo-constants", 31, 0)):
            with self.subTest(name=name, index=index):
                original = self.blobs[name]
                data = np.frombuffer(original, "<f4").copy()
                data[index] = value
                self.blobs[name] = data.tobytes()
                self.write()
                with self.assertRaisesRegex(ValueError, "history-first"):
                    audit(self.root)
                self.blobs[name] = original

    def test_missing_constants_or_shader_rejected(self):
        for name in ("warp-constants", "stereo-constants", "warp-shader", "stereo-shader"):
            original = self.blobs.pop(name)
            self.write()
            with self.assertRaisesRegex(ValueError, name):
                audit(self.root)
            self.blobs[name] = original

    def test_constants_grid_and_size(self):
        original = self.blobs["warp-constants"]
        data = np.frombuffer(original, "<f4").copy()
        data[16] = 14
        self.blobs["warp-constants"] = data.tobytes()
        self.write()
        with self.assertRaisesRegex(ValueError, "resolution mismatch"):
            audit(self.root)
        self.blobs["warp-constants"] = original[:-4]
        self.write()
        with self.assertRaisesRegex(ValueError, "warp-constants"):
            audit(self.root)

    def test_wrong_crop_rejected(self):
        self.layout_change = "other-color"
        self.write()
        with self.assertRaisesRegex(ValueError, "crop/grid/origin"):
            audit(self.root)

    def test_bad_plane_size_header_and_payload(self):
        for mode in ("size", "header", "payload"):
            with self.subTest(mode=mode):
                self.write()
                path = self.root / "after-history.afw"
                raw = path.read_bytes()
                if mode == "size":
                    path.write_bytes(raw[:-1])
                elif mode == "header":
                    path.write_bytes(b"INVALID!" + raw[8:])
                else:
                    m = self.root / "manifest.txt"
                    lines = ["payload_bytes=134217729" if s.startswith("payload_bytes=") else s
                             for s in m.read_text().splitlines()]
                    m.write_text("\n".join(lines))
                with self.assertRaises(ValueError):
                    audit(self.root)

    def test_duplicate_and_path_escape_rejected(self):
        for extra in ("blob=../warp-constants bytes=512\n", "blob=warp-constants bytes=512\n"):
            self.extra = extra
            self.write()
            with self.assertRaisesRegex(ValueError, "invalid/duplicate"):
                audit(self.root)

    def test_incomplete_manifest_rejected(self):
        path = self.root / "manifest.txt"
        path.write_text(path.read_text().replace("status=complete", "status=partial"))
        with self.assertRaisesRegex(ValueError, "incomplete/failed"):
            audit(self.root)

    def test_nonbinary_stage_alpha_rejected(self):
        self.data["after-history"][0, 0, 3] = 128
        self.write()
        with self.assertRaisesRegex(ValueError, "ownership alpha"):
            audit(self.root)

    def test_srgb_tuple_not_silently_compared(self):
        self.formats["target-color"] = 29
        self.write()
        with self.assertRaisesRegex(ValueError, "sRGB"):
            audit(self.root)

    def test_map_matches_exact_unscaled_routes(self):
        path = Path(self.temp.name) / "maps" / "own.png"
        r = audit(self.root, path)
        pixels = np.asarray(Image.open(path))
        self.assertEqual(pixels.shape, (2, 4, 3))
        expected = np.array(((1, 2, 3, 0), (1, 2, 1, 0)))
        np.testing.assert_array_equal(pixels, PALETTE[expected])
        self.assertEqual(r["ownership_map"], str(path.resolve()))
        self.assertEqual(r["map_legend_rgb"]["same_eye_history"], PALETTE[1].tolist())

    def test_cli_output_and_completed_failure_sibling_ignored(self):
        # A later session abort marker does not invalidate an already-complete
        # selected bundle, and is not an additional sample directory.
        (self.root.parent / "sample-9-eye-0-failure.txt").write_text("session ended")
        output = Path(self.temp.name) / "report" / "audit.json"
        with contextlib.redirect_stdout(io.StringIO()):
            code = main([str(self.root.parent), "--output", str(output)])
        self.assertEqual(code, 0)
        report = json.loads(output.read_text())
        self.assertEqual(len(report["samples"]), 1)
        self.assertFalse(report["quality_scored"])
        self.assertTrue(report["maps_are_measured_ownership_not_generated_warp_images"])

    def test_cli_nonzero_on_invariant_failure(self):
        self.data["after-native-hands"][0, 1, 0] = 100
        self.write()
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(main([str(self.root)]), 2)

    def test_rgb_delta_nonfinite_not_counted_equal(self):
        a = np.zeros((1, 2, 4))
        b = a.copy()
        a[0, 0, 0] = np.nan
        b[0, 1, 0] = .5
        r = rgb_delta(a, b, np.ones((1, 2), bool))
        self.assertEqual(r["nonfinite_pair_pixels"], 1)
        self.assertEqual(r["changed_rgb_pixels"], 1)
        self.assertEqual(r["max_abs_rgb"], .5)

    def test_pure_classifier_rejects_wrong_stage_grid(self):
        _, layouts, planes, _ = load(self.root)
        planes["after-stereo"] = planes["after-stereo"][:, :3]
        with self.assertRaisesRegex(ValueError, "stage grid"):
            classify(planes, layouts)


if __name__ == "__main__":
    unittest.main()
