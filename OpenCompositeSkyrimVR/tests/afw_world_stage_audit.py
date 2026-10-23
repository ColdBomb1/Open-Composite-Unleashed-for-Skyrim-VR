"""Classify recorded AFW history-first pixel ownership, without replaying a warp.

The three recorded stage alphas are internal coverage, not game transparency.
They identify same-eye history, newly accepted opposite-eye fill, and the final
native tuple/fill pass even when two stages have identical RGB. This tool never
uses retained target world RGB as a native goal. It cannot distinguish a valid
black spatial donor from the shader's black unresolved fallback, nor certify
donor coordinates outside the recorded crop. No runtime shader changes needed.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

import numpy as np
from PIL import Image

from afw_hand_trail_audit import load, manifest, need, quantize


LABELS = (
    "spatial_fill_or_unresolved",
    "same_eye_history",
    "opposite_eye_fill",
    "native_current_tuple",
    "invariant_violation",
)
PALETTE = np.array(((238, 171, 44), (51, 153, 238), (153, 85, 204),
                    (40, 200, 110), (255, 40, 60)), dtype="u1")


def capture_contract(sample, fields, layouts):
    """Validate the observed mode; alpha has different semantics in legacy AFW."""
    _, _, blobs = manifest(sample / "manifest.txt")
    constants = {}
    for name in ("warp-constants", "stereo-constants"):
        need(blobs.get(name, {}).get("bytes") == 512, "missing/invalid " + name)
        raw = (sample / (name + ".bin")).read_bytes()
        need(len(raw) == 512, "invalid " + name + " size")
        constants[name] = struct.unpack("<128f", raw)
    warp, stereo = constants["warp-constants"], constants["stereo-constants"]
    grid = (int(fields["full_width"]), int(fields["full_height"]))
    need(warp[16:18] == stereo[16:18] == grid, "constant/capture resolution mismatch")
    need(all(np.isfinite([warp[31], warp[126], warp[127], stereo[31]]))
         and warp[31] < .5 and warp[126] > .5 and warp[127] > .5
         and stereo[31] > .5, "not history-first coverage-alpha mode")
    # These blobs identify the exact executed source for a subsequent replay.
    # Their presence/hashes do not claim a general HLSL semantic proof.
    hashes = {}
    for name in ("warp-shader", "stereo-shader"):
        need(0 < blobs.get(name, {}).get("bytes", 0) <= 65536, "missing " + name)
        raw = (sample / (name + ".bin")).read_bytes()
        need(len(raw) == blobs[name]["bytes"], "invalid " + name + " size")
        hashes[name] = hashlib.sha256(raw).hexdigest()
    need(layouts["target-color"]["format"] not in (29, 91),
         "sRGB target requires explicit shader-linear tuple audit")
    return {"abi": "AFWHandTrail1_history_first_native_hands_v11",
            "alpha_semantics": "internal_binary_coverage_not_game_transparency",
            "executed_shader_sha256": hashes,
            "warp_debug_mode": warp[31], "warp_native_hands": warp[126],
            "warp_history_first": warp[127], "stereo_preserve_history": stereo[31]}


def rgb_delta(before, after, region):
    """Same-pixel stage difference, not a temporal/stereo correspondence metric."""
    a, b = before[..., :3][region], after[..., :3][region]
    finite = np.isfinite(a).all(-1) & np.isfinite(b).all(-1)
    delta = np.abs(a[finite] - b[finite])
    count = int(region.sum())
    return {"pixels": count, "finite_pair_pixels": int(finite.sum()),
            "nonfinite_pair_pixels": int((~finite).sum()),
            "changed_rgb_pixels": int((delta != 0).any(-1).sum()),
            "mean_abs_rgb": float(delta.mean()) if delta.size else None,
            "max_abs_rgb": float(delta.max()) if delta.size else None}


def classify(p, layouts):
    """Return route map plus masks. Inputs are decoded, same-grid captured planes.

    A violated ownership/copy invariant is colored as unknown/red rather than
    falsely certifying the final pixel's original donor. Native tuple validity
    uses the shader's inputs, not hand-colored pixel detection or depth dilation.
    """
    history, stereo, final = (p[name] for name in
                               ("after-history", "after-stereo", "after-native-hands"))
    need(history.shape == stereo.shape == final.shape and history.shape[-1] == 4,
         "stage grid/channel mismatch")
    need(all(np.isin(stage[..., 3], (0, 1)).all() for stage in (history, stereo, final)),
         "invalid stage ownership alpha")
    shape = history.shape[:2]
    need(all(value.shape[:2] == shape for value in p.values()), "plane grid mismatch")
    target, depth, motion = p["target-color"], p["target-depth"], p["target-motion"]
    need(target.shape[-1] == 4 and depth.shape[-1] == 1 and motion.shape[-1] == 2,
         "native tuple channel mismatch")
    need(layouts["target-color"]["format"] not in (29, 91),
         "sRGB target requires explicit shader-linear tuple audit")
    mask = p["target-mask"][..., 0] == 255
    native = (mask & np.isfinite(target).all(-1) & np.isfinite(depth).all(-1)
              & np.isfinite(motion).all(-1) & (depth[..., 0] >= 0) & (depth[..., 0] < 1))
    h, s = history[..., 3] > .5, stereo[..., 3] > .5
    color_expected = quantize(target[..., :3], layouts["after-native-hands"]["format"])
    depth_expected = quantize(depth, layouts["output-depth"]["format"])
    motion_expected = quantize(motion, layouts["output-motion"]["format"])
    violations = {
        # Coverage protection in CSDepth is unconditional, even at a native
        # pixel that will later be replaced. Do not hide intermediate corruption.
        "accepted_history_overwritten_by_stereo": h & (history != stereo).any(-1),
        "accepted_stereo_overwritten_by_final": s & ~native & (stereo != final).any(-1),
        "history_accepted_inside_current_mask": h & mask,
        "native_tuple_mismatch": native & ((final[..., :3] != color_expected).any(-1)
             | (p["output-depth"] != depth_expected).any(-1)
             | (p["output-motion"] != motion_expected).any(-1) | (final[..., 3] != 1)),
        "final_missing_coverage": final[..., 3] != 1,
    }
    routes = np.zeros(shape, dtype="u1")
    routes[h] = 1
    routes[~h & s] = 2
    routes[native] = 3
    violations_any = np.logical_or.reduce(list(violations.values()))
    routes[violations_any] = 4
    return routes, violations, {"native": native, "current_mask": mask,
                                "history_accepted": h, "stereo_accepted": s}


def summarize(p, routes, violations, masks):
    count = routes.size
    counts = {label: int((routes == index).sum()) for index, label in enumerate(LABELS)}
    need(sum(counts.values()) == count, "nonexclusive ownership categories")
    scopes = {"entire_crop": np.ones(routes.shape, bool),
              "current_mask": masks["current_mask"],
              "outside_current_mask": ~masks["current_mask"],
              "previous_hand_only": (p["history-mask"][..., 0] == 255) & ~masks["current_mask"],
              "unmasked_target_clear_depth": ~masks["current_mask"] & (p["target-depth"][..., 0] == 1),
              "unmasked_target_geometry": ~masks["current_mask"] & np.isfinite(p["target-depth"][..., 0])
                 & (p["target-depth"][..., 0] >= 0) & (p["target-depth"][..., 0] < 1)}
    scope_reports = {}
    for name, region in scopes.items():
        n = int(region.sum())
        scope_reports[name] = {"pixels": n, "routes": {
            label: int((region & (routes == index)).sum()) for index, label in enumerate(LABELS)}}
    pairs = {"history_to_stereo": (p["after-history"], p["after-stereo"]),
             "stereo_to_final": (p["after-stereo"], p["after-native-hands"])}
    stage_deltas = {name: {"entire_crop": rgb_delta(a, b, scopes["entire_crop"]),
                           "by_final_route": {label: rgb_delta(a, b, routes == index)
                                              for index, label in enumerate(LABELS)}}
                    for name, (a, b) in pairs.items()}
    return {
        "pixels": count, "routes": counts,
        "route_fractions": {name: n / count for name, n in counts.items()},
        "stage_invariants_pass": counts["invariant_violation"] == 0,
        "invariant_violation_counts_nonexclusive": {name: int(mask.sum()) for name, mask in violations.items()},
        "native_valid_input_tuple_pixels": int(masks["native"].sum()),
        "native_invalid_input_pixels": int((masks["current_mask"] & ~masks["native"]).sum()),
        "observed_history_coverage_pixels": int(masks["history_accepted"].sum()),
        "observed_stereo_new_coverage_pixels": int((~masks["history_accepted"] & masks["stereo_accepted"]).sum()),
        "scopes": scope_reports, "same_pixel_stage_rgb_deltas": stage_deltas,
    }


def audit(sample, map_path=None):
    sample = Path(sample)
    fields, layouts, p, crop = load(sample)
    contract = capture_contract(sample, fields, layouts)
    routes, violations, masks = classify(p, layouts)
    report = {"sample": str(sample.resolve()), "eye": int(fields["eye"]),
              "generation": int(fields["generation"]), "full_grid": [int(fields["full_width"]), int(fields["full_height"])],
              "crop_xywh": list(crop), "contract": contract,
              "native_world_goal": False, "quality_scored": False,
              "target_role": "retained_current_hand_shading_and_skipped_world_NOT_native_world",
              "input_native_shading_freshness_proven": False,
              "outside_crop": "unknown_not_analyzed",
              "donor_coordinates_certified": False,
              "detailed_history_rejection": "not_inferred_from_stage_alpha",
              "spatial_fill_or_unresolved": "final_branch_observed_no_exact_donor_or_success_claim",
              **summarize(p, routes, violations, masks)}
    if map_path is not None:
        path = Path(map_path)
        path.parent.mkdir(parents=True, exist_ok=True)
        Image.fromarray(PALETTE[routes]).save(path)
        report["ownership_map"] = str(path.resolve())
        report["map_coordinates"] = "unscaled_capture_crop_origin_is_crop_xywh"
        report["map_legend_rgb"] = {name: color.tolist() for name, color in zip(LABELS, PALETTE)}
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="HandTrail root or one completed sample")
    parser.add_argument("--output", type=Path, help="JSON report destination")
    parser.add_argument("--maps", type=Path, help="Optional directory for unscaled ownership PNGs")
    args = parser.parse_args(argv)
    samples = [args.capture] if (args.capture / "manifest.txt").exists() else sorted(
        p for p in args.capture.glob("sample-*-eye-*") if p.is_dir())
    need(samples, "no sample directories")
    reports = [audit(sample, args.maps / (sample.name + "-ownership.png") if args.maps else None)
               for sample in samples]
    text = json.dumps({"native_world_goal": False, "quality_scored": False,
                       "maps_are_measured_ownership_not_generated_warp_images": True,
                       "samples": reports}, indent=2, allow_nan=False)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text + "\n", encoding="utf-8")
    print(text)
    return 0 if all(r["stage_invariants_pass"] for r in reports) else 2


if __name__ == "__main__":
    raise SystemExit(main())
