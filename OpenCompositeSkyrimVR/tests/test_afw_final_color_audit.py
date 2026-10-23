"""Small original-pixel fixtures for the bounded final-color capture auditor."""
import contextlib
import hashlib
import io
import json
import tempfile
import unittest
from pathlib import Path

import numpy as np

from afw_final_color_audit import audit, copy_metrics, load_final, scene_transfer_metrics


class FinalColorAuditTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.sample = self.root / "sample-1.txt"
        self.fields = dict(
            material_oracle_version="1", final_color_capture_version="2",
            bundle_complete="1", production_input="0", sequence="123",
            candidate_player_materials="1", source_eye="0", native_eye_bits="1",
            full_world_color_frames_limit="0",
            reference="skipped_world_native_player_candidate_NOT_native_goal",
        )
        self.planes = {}
        for eye in (0, 1):
            self.rgba(f"eye{eye}-post-deferred", (160, 80, 40, 255))
            self.rgba(f"eye{eye}-submitted", (30, 40, 50, 255))
            self.plane(f"eye{eye}-original-write-coverage", 2, 2, 62, 1,
                       bytes([0, 1, 1, 0]))

    def plane(self, name, w, h, fmt, bpp, data):
        self.planes[name] = ((w, h, fmt, bpp), bytes(data))

    def rgba(self, name, color):
        self.plane(name, 2, 2, 28, 4, bytes(color) * 4)

    def copy(self, suffix="eye0", version=2, source_slots=(0,), unchanged=True):
        prefix = "final-draw49"
        self.fields["final_color_capture_version"] = str(version)
        self.fields[prefix + "_scope"] = "ISHDRTonemapBlendCinematic"
        self.fields[prefix + "_blend_rt0"] = "enable=1 src=2 dst=5"
        before = bytes([30, 40, 50, 255]) * 4
        after = before if unchanged else bytes([200, 10, 20, 255]) + before[4:]
        self.plane(f"{prefix}-destination-before-{suffix}", 2, 2, 28, 4, before)
        self.plane(f"{prefix}-destination-after-{suffix}", 2, 2, 28, 4, after)
        for slot in source_slots:
            name = (f"{prefix}-source-before-{suffix}" if version == 1 else
                    f"{prefix}-source-t{slot}-before-{suffix}")
            self.rgba(name, (0, 0, 0, 255))
        return prefix

    def save(self, overrides=None, extra_lines=()):
        fields = dict(self.fields)
        fields["planes"] = str(len(self.planes))
        fields["payload_bytes"] = str(sum(len(p[1]) for p in self.planes.values()))
        for name, (layout, data) in self.planes.items():
            fields[name + "_layout"] = ",".join(map(str, layout))
            self.sample.with_name(self.sample.stem + "-" + name + ".bin").write_bytes(data)
        fields.update(overrides or {})
        self.sample.write_text("".join(f"{k}={v}\n" for k, v in fields.items()) +
                               "".join(line + "\n" for line in extra_lines))
        return self.sample

    def loaded_metrics(self, prefix, suffix="eye0", coverage=None):
        _, arrays, raw, _, _ = load_final(self.save())
        return copy_metrics(arrays, raw, prefix, suffix, coverage)

    def test_v1_original_t0_and_required_eye_planes(self):
        prefix = self.copy(version=1)
        fields, arrays, raw, layouts, buffers = load_final(self.save())
        self.assertEqual(fields["final_color_capture_version"], "1")
        self.assertEqual(arrays["eye0-post-deferred"].shape, (2, 2, 4))
        self.assertEqual(layouts["eye0-submitted"], (2, 2, 28, 4))
        self.assertEqual(raw["eye0-submitted"], bytes([30, 40, 50, 255]) * 4)
        self.assertEqual(buffers, {})
        report = copy_metrics(arrays, raw, prefix, "eye0")
        self.assertEqual([s["plane"] for s in report["sources"]],
                         [prefix + "-source-before-eye0"])

    def test_v2_independent_t1_without_t0(self):
        prefix = self.copy(source_slots=(1,))
        report = self.loaded_metrics(prefix)
        self.assertEqual([s["plane"] for s in report["sources"]],
                         [prefix + "-source-t1-before-eye0"])
        self.assertFalse(report["sources"][0]["source_equals_destination_before_bytes"])

    def test_v2_two_source_slots_remain_distinct(self):
        prefix = self.copy(source_slots=(0, 1))
        self.rgba(prefix + "-source-t1-before-eye0", (30, 40, 50, 255))
        report = self.loaded_metrics(prefix)
        self.assertEqual(len(report["sources"]), 2)
        self.assertFalse(report["sources"][0]["source_equals_destination_before_bytes"])
        self.assertTrue(report["sources"][1]["source_equals_destination_before_bytes"])

    def test_fmt_zero_buffers_not_decoded_as_images(self):
        data = bytes(range(32))
        name = "final-draw49-ps-b2"
        self.plane(name, 32, 1, 0, 1, data)
        self.fields[name + "_range"] = "0,2"
        _, arrays, raw, layouts, buffers = load_final(self.save())
        self.assertNotIn(name, arrays)
        self.assertEqual(raw[name], data)
        self.assertEqual(layouts[name], (32, 1, 0, 1))
        self.assertEqual(buffers[name], dict(bytes=32, bound_range="0,2",
                                           sha256=hashlib.sha256(data).hexdigest()))

    def test_black_alpha_one_unchanged_overlay_is_reported_not_rejected(self):
        prefix = self.copy()
        report = self.loaded_metrics(prefix)
        self.assertEqual(report["output_changed_pixels"], 0)
        self.assertTrue(report["after_equals_submit_bytes"])
        source = report["sources"][0]
        self.assertTrue(source["uniform_black_alpha_one"])
        self.assertEqual((source["source_alpha_min"], source["source_alpha_max"]), (1, 1))
        self.assertFalse(source["source_equals_destination_before_bytes"])
        self.assertNotIn("copy_failed", report)

    def test_changed_before_after_and_coverage_intersection(self):
        prefix = self.copy(unchanged=False)
        coverage = np.array([[True, False], [False, False]])
        report = self.loaded_metrics(prefix, coverage=coverage)
        self.assertEqual(report["output_changed_pixels"], 1)
        self.assertEqual(report["output_changed_coverage_pixels"], 1)
        self.assertFalse(report["after_equals_submit_bytes"])

    def test_mismatched_coverage_not_silently_resized(self):
        prefix = self.copy(unchanged=False)
        report = self.loaded_metrics(prefix, coverage=np.ones((1, 1), dtype=bool))
        self.assertNotIn("output_changed_coverage_pixels", report)

    def test_alpha_only_change_not_counted_as_rgb_change(self):
        prefix = self.copy()
        self.rgba(prefix + "-destination-after-eye0", (30, 40, 50, 128))
        report = self.loaded_metrics(prefix)
        self.assertEqual(report["output_changed_pixels"], 0)
        self.assertFalse(report["after_equals_submit_bytes"])

    def test_nonuniform_black_alpha_not_called_neutral_alpha_one(self):
        prefix = self.copy()
        self.plane(prefix + "-source-t0-before-eye0", 2, 2, 28, 4,
                   bytes([0, 0, 0, 0]) + bytes([0, 0, 0, 255]) * 3)
        source = self.loaded_metrics(prefix)["sources"][0]
        self.assertFalse(source["uniform_black_alpha_one"])
        self.assertEqual((source["source_alpha_min"], source["source_alpha_max"]), (0, 1))

    def test_reject_incomplete_bundle(self):
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            load_final(self.save({"bundle_complete": "0"}))

    def test_reject_unsupported_capture_version(self):
        for value in ("0", "3", "", "2.0"):
            with self.subTest(version=value), self.assertRaisesRegex(ValueError, "Unsupported"):
                load_final(self.save({"final_color_capture_version": value}))

    def test_reject_bad_byte_counts(self):
        for delta in (-1, 1):
            with self.subTest(delta=delta):
                path = self.save()
                binary = path.with_name("sample-1-eye0-submitted.bin")
                binary.write_bytes(bytes(16 + delta))
                with self.assertRaisesRegex(ValueError, "byte count"):
                    load_final(path)

    def test_reject_unsafe_plane_names_before_opening(self):
        for name in ("../outside", "..\\outside", "C:\\outside", "bad/name", "bad_name"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Invalid plane name"):
                load_final(self.save({name + "_layout": "1,1,62,1"}))

    def test_reject_payload_budget_without_allocating_large_plane(self):
        with self.assertRaisesRegex(ValueError, "budget"):
            load_final(self.save({"too-large_layout": "65536,513,28,4"}))

    def test_reject_duplicate_layout_metadata(self):
        with self.assertRaisesRegex(ValueError, "Duplicate metadata"):
            load_final(self.save(extra_lines=("eye0-submitted_layout=2,2,28,4",)))

    def test_reject_duplicate_completion_metadata(self):
        with self.assertRaisesRegex(ValueError, "Duplicate metadata"):
            load_final(self.save(extra_lines=("bundle_complete=0",)))

    def test_reject_invalid_plane_dimensions(self):
        for layout in ("0,1,62,1", "-1,1,62,1", "65537,1,62,1", "1,16385,62,1", "1,1,28,3"):
            with self.subTest(layout=layout), self.assertRaisesRegex(ValueError, "dimensions"):
                load_final(self.save({"invalid_layout": layout}))

    def test_reject_malformed_buffer_layout(self):
        for layout in ((2, 2, 0, 1), (2, 1, 0, 2)):
            with self.subTest(layout=layout):
                self.plane("bad-buffer", *layout, bytes(layout[0] * layout[1] * layout[3]))
                with self.assertRaisesRegex(ValueError, "buffer plane"):
                    load_final(self.save())

    def test_reject_wrong_bundle_totals(self):
        for overrides in ({"payload_bytes": "0"}, {"planes": "0"}):
            with self.subTest(overrides=overrides), self.assertRaisesRegex(ValueError, "totals mismatch"):
                load_final(self.save(overrides))

    def test_reject_missing_required_eye_plane(self):
        del self.planes["eye1-post-deferred"]
        with self.assertRaisesRegex(ValueError, "Required final-color plane absent"):
            load_final(self.save())

    def test_reject_invalid_candidate_eye_role(self):
        with self.assertRaisesRegex(ValueError, "candidate role"):
            load_final(self.save({"source_eye": "1", "native_eye_bits": "1"}))

    def test_opposite_candidate_eye_parity_loads(self):
        fields, _, _, _, _ = load_final(self.save({"source_eye": "1", "native_eye_bits": "2"}))
        self.assertEqual(fields["source_eye"], "1")

    def test_metrics_reject_incomplete_copy_pair(self):
        prefix = self.copy()
        del self.planes[prefix + "-destination-after-eye0"]
        with self.assertRaisesRegex(ValueError, "Incomplete before/after"):
            self.loaded_metrics(prefix)

    def test_metrics_reject_different_before_after_grids(self):
        prefix = self.copy()
        self.plane(prefix + "-destination-after-eye0", 1, 1, 28, 4, bytes([30, 40, 50, 255]))
        with self.assertRaisesRegex(ValueError, "grid mismatch"):
            self.loaded_metrics(prefix)

    def test_mono_copy_has_no_inferred_eye(self):
        prefix = self.copy(suffix="mono", source_slots=(1,))
        self.save()
        output = self.root / "out"
        with contextlib.redirect_stdout(io.StringIO()):
            audit(self.root, output)
        result = json.loads((output / "audit.json").read_text())[0]
        mono = result["unknown_eye_mono_copies"]
        self.assertEqual(len(mono), 1)
        self.assertEqual(mono[0]["pass_id"], prefix)
        self.assertNotIn("eye", mono[0])
        self.assertNotIn("after_equals_submit_bytes", mono[0])
        self.assertEqual([e["copies"] for e in result["eyes"]], [[], []])

    def test_audit_ignores_later_failure_receipts_for_completed_samples(self):
        self.copy()
        self.save()
        # A later quit receipt must not override an already completed sample.
        (self.root / "sample-1-failure.txt").write_text("bundle_complete=0\ninvalid_layout=1,1,28,4\n")
        (self.root / "sample-2-failure.txt").write_text("bundle_complete=0\n")
        output = self.root / "out"
        with contextlib.redirect_stdout(io.StringIO()):
            audit(self.root, output)
        results = json.loads((output / "audit.json").read_text())
        self.assertEqual([r["sample"] for r in results], ["sample-1"])
        self.assertTrue((output / "sample-1-eye0-stages.png").is_file())

    def test_failure_receipts_alone_are_not_completed_samples(self):
        (self.root / "sample-1-failure.txt").write_text("bundle_complete=0\n")
        with self.assertRaisesRegex(ValueError, "No completed"):
            audit(self.root, self.root / "out")


    def scene_transfer(self, eye=0):
        before = f'final-dispatch42-destination-after-eye{eye}'
        after = f'final-draw43-source-t1-before-eye{eye}'
        self.fields['final-dispatch42_scope'] = 'ISCopySubRegionCS/Dispatch'
        self.fields['final-draw43_scope'] = 'ISHDRTonemapBlendCinematic'
        self.rgba(before, (120, 180, 240, 255))
        self.rgba(after, (100, 150, 200, 255))
        for i, name in enumerate((before, after)):
            self.fields[name + '_source'] = f'4,2,{100+i}'
            self.fields[name + '_rect'] = f'{2*eye},0,{2*eye+2},2'
        self.fields[f'eye{eye}-original-write-coverage_rect'] = f'{2*eye},0,{2*eye+2},2'
        return before, after

    def transfer_report(self, eye=0):
        fields, arrays, raw, layouts, _ = load_final(self.save())
        return scene_transfer_metrics(fields, arrays, raw, layouts, eye)

    def test_scene_transfer_reports_same_eye_interval_not_producer(self):
        self.scene_transfer()
        record, = self.transfer_report()
        self.assertEqual(record['interpretation'], 'same_eye_interval_not_identified_producer')
        self.assertEqual((record['from_resource'], record['to_resource']), ('100', '101'))
        self.assertEqual(record['changed_pixels'], 4)
        self.assertEqual(record['changed_coverage_pixels'], 2)
        np.testing.assert_allclose(record['median_rgb_ratio_nonzero_source'], [5/6]*3)

    def test_scene_transfer_cannot_infer_other_eye(self):
        self.scene_transfer(eye=0)
        self.assertEqual(self.transfer_report(eye=1), [])

    def test_scene_transfer_requires_matching_crop_and_resource_grid(self):
        for key, value in (('_rect', '1,0,3,2'), ('_source', '8,2,101'), ('_source', '')):
            with self.subTest(key=key, value=value):
                _, after = self.scene_transfer()
                self.fields[after + key] = value
                record, = self.transfer_report()
                self.assertEqual(record['omission'], 'unverified_matching_grid_format_or_crop')
                self.assertNotIn('changed_pixels', record)

    def test_scene_transfer_zero_source_has_no_infinite_ratio(self):
        before, after = self.scene_transfer()
        self.rgba(before, (0, 0, 0, 255))
        self.rgba(after, (0, 0, 0, 255))
        record, = self.transfer_report()
        self.assertEqual(record['median_rgb_ratio_nonzero_source'], [None]*3)
        self.assertEqual(record['changed_pixels'], 0)

    def test_scene_transfer_does_not_apply_offset_coverage(self):
        self.scene_transfer()
        self.fields['eye0-original-write-coverage_rect'] = '1,0,3,2'
        record, = self.transfer_report()
        self.assertEqual(record['changed_pixels'], 4)
        self.assertNotIn('changed_coverage_pixels', record)

    def test_scene_transfer_uses_latest_preceding_copy(self):
        before, _ = self.scene_transfer()
        self.fields['final-dispatch40_scope'] = 'ISCopySubRegionCS/Dispatch'
        self.rgba('final-dispatch40-destination-after-eye0', (200, 200, 200, 255))
        record, = self.transfer_report()
        self.assertEqual(record['from_plane'], before)

    def test_unscoped_phase_is_not_invented_shader_scope(self):
        prefix = self.copy()
        self.fields[prefix + '_scope'] = ''
        self.fields[prefix + '_phase'] = 'post-copy-pre-hdr'
        self.save()
        with contextlib.redirect_stdout(io.StringIO()):
            audit(self.root, self.root / 'out')
        report = json.loads((self.root / 'out/audit.json').read_text())[0]['eyes'][0]['copies'][0]
        self.assertEqual(report['scope'], '')
        self.assertEqual(report['phase'], 'post-copy-pre-hdr')


if __name__ == "__main__":
    unittest.main()
