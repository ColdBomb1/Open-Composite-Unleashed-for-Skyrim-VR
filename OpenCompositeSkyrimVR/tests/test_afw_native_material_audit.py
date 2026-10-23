import unittest
from afw_native_material_audit import clearance_report, stage_report, submitted_material_rect, shadow_receipt_report, coverage_report


class ClearanceTests(unittest.TestCase):
    def candidate(self, mask=253, count=6):
        result = {"eye0_candidate_player_draws": str(count),
                  "eye0_candidate_required_clear_mask": "253",
                  "eye0_candidate_observed_clear_mask": str(mask),
                  "eye0_candidate_clear_values_verified": str(int(count > 0 and mask == 255)),
                  "eye0_candidate_required_clear_values_verified": str(int(count > 0 and mask & 253 == 253)),
                  "eye0_candidate_background_motion_validated": "0"}
        result.update({f"eye0_game_clear{i}": "0,0,0,0.5" for i in range(8) if mask & (1 << i)})
        return result

    def test_known_shading_unknown_motion(self):
        r = clearance_report(self.candidate(), 0)
        self.assertTrue(r["required_clear_values_verified"])
        self.assertFalse(r["clear_values_verified"])
        self.assertFalse(r["background_motion_validated"])

    def test_all_known_and_no_draw(self):
        self.assertTrue(clearance_report(self.candidate(255), 0)["clear_values_verified"])
        self.assertFalse(clearance_report(self.candidate(0, 0), 0)["required_clear_values_verified"])

    def test_unobserved_motion_value_rejected(self):
        m = self.candidate(); m["eye0_game_clear1"] = "0,0,0,0"
        with self.assertRaisesRegex(ValueError, "fabricated"):
            clearance_report(m, 0)

    def test_false_certificates_rejected(self):
        for key in ("eye0_candidate_clear_values_verified", "eye0_candidate_background_motion_validated"):
            m = self.candidate(); m[key] = "1"
            with self.assertRaises(ValueError):
                clearance_report(m, 0)
        m = self.candidate(249); m["eye0_candidate_required_clear_values_verified"] = "1"
        with self.assertRaises(ValueError):
            clearance_report(m, 0)

    def test_unknown_legacy_evidence(self):
        r = clearance_report({"eye0_candidate_player_draws": "0", "eye0_candidate_clear_values_verified": "0",
                              "eye0_game_clear1": "0,0,0,0"}, 0)
        self.assertIsNone(r["required_clear_values_verified"])
        self.assertIsNone(r["observed_clear_mask"])


class StageTests(unittest.TestCase):
    def coverage_fixture(self):
        meta, layouts = self.wide_fixture()
        meta.update(sequence="123", coverage_sequence="123", coverage_draws="6", original_write_coverage_version="1",
                    coverage_method="original_ps_finite_write_private_mrt0_nan_clear",
                    coverage_final_visibility_certified="0", coverage_motion_endpoints_certified="0")
        planes = {}
        for eye in (0, 1):
            name = f"eye{eye}-original-write-coverage"
            layouts[name] = (64, 64, 62, 1)
            meta[name+"_rect"] = meta[f"eye{eye}-mrt0_rect"]
            meta[name+"_source"] = "128,64,999"
            meta[f"eye{eye}_candidate_coverage_draws"] = meta[f"eye{eye}_candidate_player_draws"] = "6"
            planes[name] = bytes([0, 255])*2048
        return meta, planes, layouts

    def test_coverage_contract(self):
        report = coverage_report(*self.coverage_fixture())
        self.assertTrue(report["available"])
        self.assertFalse(report["final_visibility_certified"])
        self.assertEqual(report["eyes"][0]["written_pixels_in_crop"], 2048)
        self.assertFalse(coverage_report({}, {}, {})["available"])

    def test_coverage_rejects_false_or_partial_evidence(self):
        for key, value in (("coverage_sequence", "122"), ("coverage_draws", "0"),
                           ("coverage_final_visibility_certified", "1"), ("coverage_motion_endpoints_certified", "1"),
                           ("eye1_candidate_coverage_draws", "5"), ("eye0_candidate_player_draws", "7"),
                           ("eye1-original-write-coverage_rect", "0,0,64,64")):
            m, p, l = self.coverage_fixture(); m[key] = value
            with self.assertRaises(ValueError, msg=key):
                coverage_report(m, p, l)
        m, p, l = self.coverage_fixture(); p["eye0-original-write-coverage"] = bytes([128])*4096
        with self.assertRaisesRegex(ValueError, "Nonbinary"):
            coverage_report(m, p, l)
        m, p, l = self.coverage_fixture(); del l["eye1-original-write-coverage"]
        with self.assertRaises(ValueError):
            coverage_report(m, p, l)
        m, p, l = self.coverage_fixture(); del m["original_write_coverage_version"]
        with self.assertRaisesRegex(ValueError, "lack contract"):
            coverage_report(m, p, l)

    def fixture(self, count=1):
        meta = {"stage_capture_version": "1", "post_outputs_are_original_dispatches": "1",
                "post_sss_passes": str(count), "post_deferred_passes": "1", "eye_dimensions": "64,64"}
        layouts = {}
        for eye in (0, 1):
            name = f"eye{eye}-mrt0"
            layouts[name] = (64, 64, 26, 4)
            meta[name + "_source"] = "128,64,100"
            meta[name + "_rect"] = f"{eye*64},0,{(eye+1)*64},64"
        for stage in [f"post-sss-{i+1}" for i in range(count)] + ["post-deferred"]:
            meta[stage + "_label"] = "DeferredCompositeCS.hlsl" if stage == "post-deferred" else "SeparableSSSCS.hlsl"
            meta[stage + "_dispatch"] = "16,8,1"
            for eye in (0, 1):
                name = f"eye{eye}-{stage}"
                layouts[name] = (64, 64, 26, 4)
                meta[name + "_source"] = "128,64,100" if stage == "post-deferred" else "128,64,200"
                meta[name + "_rect"] = meta[f"eye{eye}-mrt0_rect"]
        return meta, layouts

    def test_original_outputs_are_not_native_goal(self):
        for count in (1, 2):
            report = stage_report(*self.fixture(count))
            self.assertTrue(report["available"])
            self.assertEqual(report["sss_passes"], count)
            self.assertFalse(report["native_goal_available"])
        self.assertFalse(stage_report({}, {})["available"])

    def test_submit_rect_normalization(self):
        for source_width in (2578, 5156):
            for eye in (0, 1):
                for flip in (0, 1):
                    x = eye*2578 if source_width == 5156 else 0
                    y = 2578-1878 if flip else 1472
                    meta = {"eye_dimensions": "2578,2578", f"eye{eye}_submit_flags": str(flip),
                            f"eye{eye}-submitted_source": f"{source_width},2578,100",
                            f"eye{eye}-submitted_rect": f"{x},{y},{x+2578},{y+406}"}
                    self.assertEqual(submitted_material_rect(meta, eye), (eye*2578, 1472, (eye+1)*2578, 1878))

    def wide_fixture(self):
        meta, layouts = self.fixture()
        meta.update(stage_crop_version="1", material_crop="full_eye_width_equal_area_lower_band",
                    submitted_candidate_isolated_player_layer="0", stage_payload_preflight_bytes="100000")
        for eye in (0, 1):
            meta[f"eye{eye}_submit_flags"] = "0"
            for suffix in [*(f"mrt{i}" for i in range(8)), "sss-depth", "submitted-depth", "submitted-motion", "submitted"]:
                name = f"eye{eye}-{suffix}"; layouts[name] = (64, 64, 26, 4)
                meta[name+"_source"] = "128,64,100"
                meta[name+"_rect"] = f"{eye*64},0,{(eye+1)*64},64"
        return meta, layouts

    def test_wide_stage_contract(self):
        self.assertTrue(stage_report(*self.wide_fixture())["wide_crop"])
        for key, value in (("stage_crop_version", "2"), ("submitted_candidate_isolated_player_layer", "1"),
                           ("stage_payload_preflight_bytes", "999999999"), ("eye1-submitted_rect", "0,0,64,64"),
                           ("eye1-mrt4_rect", "0,0,64,64")):
            meta, layouts = self.wide_fixture(); meta[key] = value
            with self.assertRaises(ValueError, msg=key):
                stage_report(meta, layouts)

    def test_shadow_receipt_contract(self):
        self.assertIsNone(shadow_receipt_report({}))
        meta = {f"eye{eye}_candidate_shadow_draws": "1" for eye in (0, 1)}
        meta.update({f"eye{eye}_candidate_shadow_reader_identity": "123" for eye in (0, 1)})
        self.assertFalse(shadow_receipt_report(meta, 123)["correct_shadow_texels_certified"])
        with self.assertRaises(ValueError):
            shadow_receipt_report(meta, 124)
        for key, value in (("eye1_candidate_shadow_draws", "0"), ("eye1_candidate_shadow_draws", "2"),
                           ("eye1_candidate_shadow_reader_identity", "124")):
            bad = dict(meta); bad[key] = value
            with self.assertRaises(ValueError):
                shadow_receipt_report(bad)

    def test_incomplete_or_unknown_stage_contract_rejected(self):
        for key, value in (("stage_capture_version", "2"), ("post_outputs_are_original_dispatches", "0"),
                           ("post_sss_passes", "3"), ("post_deferred_passes", "0"),
                           ("post-sss-1_dispatch", "8,8,1"), ("post-deferred_label", "Unknown"),
                           ("eye1-post-deferred_source", "128,64,200"),
                           ("eye1-post-sss-1_rect", "0,0,64,64")):
            meta, layouts = self.fixture(); meta[key] = value
            with self.assertRaises(ValueError, msg=key):
                stage_report(meta, layouts)
        meta, layouts = self.fixture(); del layouts["eye1-post-sss-1"]
        with self.assertRaises(ValueError):
            stage_report(meta, layouts)
        meta, layouts = self.fixture(); del meta["stage_capture_version"]
        with self.assertRaises(ValueError):
            stage_report(meta, layouts)


if __name__ == "__main__":
    unittest.main()
