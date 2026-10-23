import json
import struct
import tempfile
import unittest
from pathlib import Path

import numpy as np

from afw_depth_provenance_audit import audit, load_sample, matrix_slot, parse_metadata, projection


def perspective(near=13., far=100000.):
    return np.array([[1.2, 0, 0, 0], [0, 1.3, 0, 0], [.12, -.03, far/(far-near), 1],
                     [0, 0, -near*far/(far-near), 0]], np.float64)


def lines(values):
    return "".join(f"{key}={value}\n" for key, value in values.items()).encode("ascii")


def csv(values):
    return ",".join(str(float(x)) for x in np.asarray(values).ravel())


class Fixture:
    def __init__(self, root):
        self.root = root
        (root / "capture.txt").write_bytes(lines({"format": "AFWDepthProvenance1", "passive": 1,
             "request": "consumed", "render_policy_changes": 0, "per_draw_before_after_depth": 0}))
        (root / "schedule.txt").write_bytes(lines({"selected": 2, "completed": 2, "expected": 2,
             "deadline_reached": 0, "failure": ""}))
        self.samples = []
        for i in (0, 1):
            path = root / f"sample-{i}-world-eye-{i}"
            path.mkdir()
            view = np.eye(4)
            angle = .1
            view[0, 0] = view[2, 2] = np.cos(angle)
            view[0, 2], view[2, 0] = np.sin(angle), -np.sin(angle)
            p = perspective()
            vp = view @ p
            data = np.zeros(4096, "<f4")
            for c, matrix in ((8, p), (12, p), (16, vp), (20, vp)):
                data[c*4:c*4+16] = matrix.T.ravel()
            blob = data.tobytes()
            (path / "retained-1-vs-b12.bin").write_bytes(blob)
            metadata = lines({"format": "AFWDepthProvenance1", "sequence": 20+i*7,
                "world_eye": i, "main_depth_identity": 100, "native_goal": 0,
                "render_policy_changes": 0, "per_draw_before_after_depth": 0,
                "retained-1_kind": "retained-Utility", "retained-1_ordinal": 1,
                "retained-1_depth_writer": 1, "retained-1_vs": 200, "retained-1_ps": 201,
                "retained-1_vs_b12_identity": 202, "retained-1_vs_b12_range": "0,4096",
                "retained-1_vs_b12_byte_width": len(blob),
                "retained-1_viewports": "1;0,0,16,8,0,1",
                "retained-1_effective_raster": "999,3,1,0,0,0,0,1,1,0,0",
                "retained-1_original_game_raster": "998,3,1,0,0,0,0,1,0,0,0"})
            for eye in (0, 1):
                camera = lines({"sequence": 20+i*7, "submit_eye": eye, "world_eye": i,
                    "camera_near_scalar": 5, "camera_far_scalar": 100000,
                    "rss_view": csv(view), "rss_view_projection": csv(vp),
                    "actor_position": "0,0,0", "camera_position": "0,0,0"})
                metadata += lines({"camera_eye": eye, "camera_metadata_bytes": len(camera)}) + camera + b"\n"
            (path / "metadata.txt").write_bytes(metadata)
            resources = [f"blob=retained-1-vs-b12 bytes={len(blob)}\n"]
            for eye in (0, 1):
                pixels = np.full(64, .95, "<f4").tobytes()
                header = struct.pack("<8s7I", b"AFWTEX1\0", 1, 36, 8, 8, 41, 4, 32)
                (path / f"final-depth-eye-{eye}.afw").write_bytes(header + pixels)
                resources += [f"plane=final-depth-eye-{eye} bytes=256 x={eye*8} y=0 width=8 height=8 full_width=16 full_height=8 format=41\n"]
            manifest = {"format": "AFWDepthProvenance1", "status": "complete", "error": "",
                "sample": i, "world_eye": i, "sequence": 20+i*7, "elapsed_ms": 10000+i*2000,
                "full_width": 16, "full_height": 8, "payload_bytes": len(metadata)+len(blob)+512,
                "final_eye_mask": 3, "sampling_truncated": 0, "complete_producer_coverage": 0}
            for cls in ("retained", "ordinary", "depth_tested_nonwriter"):
                seen = "_draws_seen" if cls == "depth_tested_nonwriter" else "_writers_seen"
                for suffix in (seen, "_sampled", "_not_sampled", "_predicate_omissions"):
                    manifest[cls+suffix] = 1 if cls == "retained" and suffix in (seen, "_sampled") else 0
            (path / "manifest.txt").write_bytes(lines(manifest) + "".join(resources).encode("ascii"))
            self.samples.append(path)

    def replace(self, filename, before, after, sample=0, account=False):
        path = self.samples[sample] / filename
        old = path.read_bytes()
        if isinstance(before, str):
            before, after = before.encode("ascii"), after.encode("ascii")
        assert before in old
        new = old.replace(before, after)
        path.write_bytes(new)
        if account and filename == "metadata.txt":
            m = self.samples[sample] / "manifest.txt"
            raw = m.read_text("ascii")
            token = next(s for s in raw.splitlines() if s.startswith("payload_bytes="))
            raw = raw.replace(token, "payload_bytes=" + str(int(token.split("=")[1]) + len(new)-len(old)))
            m.write_bytes(raw.encode("ascii"))


class DepthProvenanceAuditTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.f = Fixture(Path(self.temp.name))

    def test_complete_pair_and_orientation_candidates(self):
        report = audit(self.f.root)
        self.assertEqual(len(report["samples"]), 2)
        json.dumps(report, allow_nan=False)
        sample = report["samples"][0]
        self.assertTrue(sample["physical_depth_qualified"])
        self.assertFalse(sample["native_world_goal"])
        self.assertTrue(sample["records_may_repeat_original_gpu_draw"])
        producer = sample["producers"][0]
        slot = producer["matrix_slots"]["c16"]["orientations"]
        candidate = slot["raw_transposed_to_row_vector"]["rss_comparisons"][0]
        self.assertLess(candidate["max_abs_to_rss_view_projection"], 1e-6)
        self.assertAlmostEqual(candidate["projection_if_candidate_is_view_projection"]["near"], 13, places=5)
        self.assertAlmostEqual(candidate["projection_if_candidate_is_view_projection"]["submitted_scalar_comparison"]["near_minus_submitted_scalar"], 8, places=5)
        self.assertEqual(sample["camera_sections"]["0"]["submitted_scalars"]["near"], 5)
        self.assertIn("raw_rows_as_row_vector", slot)

    def test_camera_repeated_keys_are_eye_scoped(self):
        sample = load_sample(self.f.samples[0])
        self.assertEqual(sample["camera_sections"]["0"]["raw_fields"]["submit_eye"], "0")
        self.assertEqual(sample["camera_sections"]["1"]["raw_fields"]["submit_eye"], "1")

    def test_context1_physical_offset_is_respected(self):
        raw = bytearray(4096)
        expected = perspective().astype("<f4")
        raw[(16+8)*16:(16+8)*16+64] = expected.tobytes()
        matrix, reason = matrix_slot(raw, 16, 256, 8)
        self.assertIsNone(reason)
        np.testing.assert_array_equal(matrix, expected)
        self.assertIsNone(matrix_slot(raw, 16, 10, 8)[0])
        self.assertIsNone(matrix_slot(raw, 250, 256, 8)[0])

    def test_projection_qualification_does_not_interpret_arbitrary_matrix(self):
        self.assertFalse(projection(np.eye(4))["qualified"])
        self.assertFalse(projection(np.full((4, 4), np.nan))["qualified"])
        self.assertAlmostEqual(projection(perspective())["near"], 13)
        self.assertAlmostEqual(projection(perspective())["far"], 100000, places=4)

    def test_nonfinite_slot_is_explicitly_unavailable(self):
        path = self.f.samples[0] / "retained-1-vs-b12.bin"
        raw = bytearray(path.read_bytes())
        raw[8*16:8*16+4] = struct.pack("<f", float("nan"))
        path.write_bytes(raw)
        slot = load_sample(self.f.samples[0])["producers"][0]["matrix_slots"]["c8"]
        self.assertEqual(slot["reason"], "nonfinite_matrix_bytes")

    def test_nonfinite_and_out_of_range_depth_not_used_as_physical_evidence(self):
        path = self.f.samples[0] / "final-depth-eye-0.afw"
        raw = bytearray(path.read_bytes())
        raw[36:44] = struct.pack("<2f", float("nan"), 1.5)
        path.write_bytes(raw)
        sample = load_sample(self.f.samples[0])
        self.assertFalse(sample["physical_depth_qualified"])
        self.assertEqual(sample["final_depth"][0]["nonfinite"], 1)
        self.assertEqual(sample["final_depth"][0]["outside_0_1"], 1)

    def test_invalid_camera_numeric_rejected(self):
        self.f.replace("metadata.txt", "camera_near_scalar=5", "camera_near_scalar=x")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_duplicate_field_rejected(self):
        self.f.replace("manifest.txt", "status=complete\n", "status=complete\nstatus=complete\n")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_duplicate_camera_key_rejected_within_section(self):
        raw = b"camera_eye=0\ncamera_metadata_bytes=8\na=1\na=2\n\n"
        with self.assertRaises(ValueError):
            parse_metadata(raw)

    def test_camera_byte_framing_rejected(self):
        raw = b"camera_eye=0\ncamera_metadata_bytes=999\na=1\n\n"
        with self.assertRaises(ValueError):
            parse_metadata(raw)

    def test_incomplete_schedule_rejected(self):
        p = self.f.root / "schedule.txt"
        p.write_bytes(p.read_bytes().replace(b"completed=2", b"completed=1"))
        with self.assertRaises(ValueError):
            audit(self.f.root)

    def test_sample_failure_and_io_error_rejected(self):
        self.f.replace("manifest.txt", "status=complete", "status=failed")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])
        self.f.replace("manifest.txt", "status=failed", "status=complete\nio_error=1")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_crop_offset_rejected(self):
        self.f.replace("manifest.txt", "x=8 y=0", "x=7 y=0")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_truncated_depth_rejected(self):
        p = self.f.samples[0] / "final-depth-eye-0.afw"
        p.write_bytes(p.read_bytes()[:-4])
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_invalid_header_rejected(self):
        p = self.f.samples[0] / "final-depth-eye-0.afw"
        p.write_bytes(b"AFWTEX2\0" + p.read_bytes()[8:])
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_path_traversal_rejected(self):
        self.f.replace("manifest.txt", "blob=retained-1-vs-b12", "blob=../retained-1-vs-b12")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_duplicate_resource_rejected(self):
        self.f.replace("manifest.txt", "blob=retained-1-vs-b12 bytes=16384\n", "blob=retained-1-vs-b12 bytes=16384\n" * 2)
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_budget_and_payload_accounting_rejected(self):
        p = self.f.samples[0] / "manifest.txt"
        raw = p.read_text("ascii")
        token = next(s for s in raw.splitlines() if s.startswith("payload_bytes="))
        p.write_bytes(raw.replace(token, "payload_bytes=16777217").encode("ascii"))
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])
        p.write_bytes(raw.replace(token, "payload_bytes=1").encode("ascii"))
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_viewport_depth_and_bias_categories(self):
        self.f.replace("metadata.txt", "1;0,0,16,8,0,1", "1;0,0,16,8,0,0.9", account=True)
        self.f.replace("metadata.txt", "999,3,1,0,0,0,0,1,1,0,0", "999,3,1,0,7,0,0,1,1,0,0", account=True)
        r = load_sample(self.f.samples[0])["producers"][0]
        self.assertFalse(r["viewport_categories"][0]["standard_depth_range"])
        self.assertEqual(r["raster_bias"]["effective_raster"]["depth_bias"], 7)

    def test_range_starts_outside_buffer_rejected(self):
        self.f.replace("metadata.txt", "vs_b12_range=0,4096", "vs_b12_range=4096,1", account=True)
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_counter_omissions_must_account_for_observers(self):
        self.f.replace("manifest.txt", "retained_writers_seen=1", "retained_writers_seen=2")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_truncation_flag_must_match_omissions(self):
        self.f.replace("manifest.txt", "sampling_truncated=0", "sampling_truncated=1")
        with self.assertRaises(ValueError):
            load_sample(self.f.samples[0])

    def test_extra_sample_directory_rejected(self):
        (self.f.root / "sample-2-world-eye-0").mkdir()
        with self.assertRaises(ValueError):
            audit(self.f.root)

    def test_explicit_constant_omission_is_accepted(self):
        p = self.f.samples[0]
        metadata = (p / "metadata.txt").read_bytes()
        extra = b"retained-1_vs_b12_omission=unsupported_size_or_range\n"
        (p / "metadata.txt").write_bytes(metadata + extra)
        m = (p / "manifest.txt").read_text("ascii")
        token = next(s for s in m.splitlines() if s.startswith("payload_bytes="))
        m = m.replace(token, "payload_bytes=" + str(int(token.split("=")[1]) - 16384 + len(extra)))
        m = m.replace("blob=retained-1-vs-b12 bytes=16384\n", "")
        (p / "manifest.txt").write_bytes(m.encode("ascii"))
        sample = load_sample(p)
        self.assertEqual(sample["producers"][0]["constant_omission"], "unsupported_size_or_range")


if __name__ == "__main__":
    unittest.main()
