"""Measure captured current/history depth disagreement and camera motion.

CPU projection is a diagnostic, not GPU-exact HLSL replay. All four historical
depth taps must be inside the capture before a rejection reason is analyzed.
No retained target world color is treated as a native goal or used as a donor.
"""
import argparse
import json
import struct
from pathlib import Path

import numpy as np

from afw_hand_trail_audit import load, need
from afw_sky_history_reject_audit import classify as history_classify, stats
from afw_world_stage_audit import capture_contract, classify as owner_classify, LABELS


def camera(path):
    raw = Path(path).read_bytes()
    need(len(raw) == 300, "invalid camera structure size")
    f = np.frombuffer(raw, "<f4")
    u = np.frombuffer(raw, "<u4")
    # These are field-presence bitmasks, not booleans. View/actor/camera
    # positions require geometry bits 0..2; origin delta is not used here.
    need((u[48] & 1) != 0 and (u[74] & 7) == 7, "invalid camera or geometry metadata")
    result = {"current_vp": f[:16].reshape(4, 4).astype(float),
              "view": f[49:65].reshape(4, 4).astype(float),
              "actor": f[65:68].astype(float), "position": f[68:71].astype(float),
              "origin_delta": f[71:74].astype(float)}
    need(all(np.isfinite(value).all() for value in result.values()), "nonfinite camera metadata")
    return result


def camera_difference(previous, current):
    a, b = previous["view"][:3, :3], current["view"][:3, :3]
    orthogonal_error = max(np.max(np.abs(a @ a.T - np.eye(3))),
                           np.max(np.abs(b @ b.T - np.eye(3))))
    rotation = b @ a.T
    sine = np.linalg.norm([rotation[2, 1] - rotation[1, 2], rotation[0, 2] - rotation[2, 0],
                           rotation[1, 0] - rotation[0, 1]]) / 2
    angle = float(np.degrees(np.arctan2(sine, (np.trace(rotation) - 1) / 2)))
    return {
        "camera_position_delta_engine_units": (current["position"] - previous["position"]).tolist(),
        "camera_position_delta_length_engine_units": float(np.linalg.norm(current["position"] - previous["position"])),
        "actor_position_delta_engine_units": (current["actor"] - previous["actor"]).tolist(),
        "view_rotation_orthogonality_error": float(orthogonal_error),
        "view_rotation_delta_degrees": angle if orthogonal_error < 1e-4 else None,
        "game_units_not_assumed_meters": True,
    }


def projection_contract(c):
    """Factor recorded row-vector VP = V*P; accept conventional LH D3D only."""
    projection = np.linalg.solve(c["view"], c["current_vp"])
    shape = projection.copy()
    for row, column in ((0, 0), (1, 1), (2, 0), (2, 1), (2, 2), (2, 3), (3, 2)):
        shape[row, column] = 0
    conventional = (np.max(np.abs(shape)) < 1e-5 and abs(projection[2, 3] - 1) < 1e-5
                    and projection[2, 2] > 1 and projection[3, 2] < 0)
    return {"projection_row_major": projection.tolist(),
            "conventional_lh_d3d_projection": bool(conventional),
            "derived_near_engine_units": float(-projection[3, 2] / projection[2, 2]) if conventional else None,
            "derived_far_engine_units": float(-projection[3, 2] / (projection[2, 2] - 1)) if conventional else None,
            "factorization": "inverse(recorded_view) * recorded_currentVP"}


def depth_metrics(p, constants, crop, dtype=np.float32):
    r = history_classify(p, constants, crop, dtype=dtype, policy="sky_bounded")
    x, y, width, height = crop
    expected = r["expected"]
    best_abs = np.full(expected.shape, np.inf)
    best_signed = np.zeros(expected.shape)
    for oy in (0, 1):
        for ox in (0, 1):
            qx = np.clip(r["base"][..., 0] + ox - x, 0, width - 1)
            qy = np.clip(r["base"][..., 1] + oy - y, 0, height - 1)
            z = p["history-depth"][qy, qx, 0]
            valid = ((p["history-mask"][qy, qx, 0] == 0) & np.isfinite(z)
                     & (z >= 0) & (z <= 1) & np.isfinite(p["history-color"][qy, qx]).all(-1))
            signed = expected - z
            better = valid & (np.abs(signed) < best_abs)
            best_abs[better] = np.abs(signed[better])
            best_signed[better] = signed[better]
    world = r["eligible"]
    actual = p["after-history"][..., 3] > .5
    half_handfree = r["handfree_weight"] >= .5
    depth_only = (world & r["input_valid"] & r["project_valid"] & r["uv_valid"] & r["z_valid"]
                  & half_handfree & (r["weight"] < .5))
    yy, xx = np.indices((height, width))
    displacement = r["uv"] * constants[16:18] - np.stack((xx + x + .5, yy + y + .5), -1)
    comparable = world & np.isfinite(best_abs)
    rejected_comparable = comparable & ~actual
    report = {
        "method": str(np.dtype(dtype)) + " explicit mul/add CPU projection; not GPU-exact",
        "world_four_tap_interior_pixels": int(world.sum()),
        "uncaptured_footprint_world_pixels": int(((p["target-mask"][..., 0] == 0) & ~r["interior"]).sum()),
        "actual_history_accepted_interior": int((world & actual).sum()),
        "cpu_history_accepted_interior": int(r["accepted"].sum()),
        "cpu_actual_acceptance_mismatch_interior": int((world & (r["accepted"] != actual)).sum()),
        "half_weight_valid_hand_free_history_pixels": int((world & half_handfree).sum()),
        "valid_projection_but_depth_disagreement_pixels": int(depth_only.sum()),
        "actual_rejected_with_valid_projection_but_depth_disagreement_pixels": int((depth_only & ~actual).sum()),
        "input_target_raw_depth": stats(r["d"], world),
        "projected_expected_history_raw_depth": stats(expected, world),
        "closest_history_tap_signed_expected_minus_history": stats(best_signed, comparable),
        "raw_depth_complement_ratio_closest_history_over_projected_target": stats(
            (1 - expected + best_signed) / np.maximum(1 - expected, 1e-12), comparable & (expected < 1)),
        "rejected_closest_history_tap_abs_error_over_tolerance": stats(best_abs / r["tolerance"], rejected_comparable),
        "projected_same_eye_motion_pixels": stats(np.linalg.norm(displacement, axis=-1), world),
        "projected_same_eye_dx_pixels": stats(displacement[..., 0], world),
        "projected_same_eye_dy_pixels": stats(displacement[..., 1], world),
    }
    return report, r


def audit(sample):
    sample = Path(sample)
    fields, layouts, p, crop = load(sample)
    contract = capture_contract(sample, fields, layouts)
    shader = (sample / "warp-shader.bin").read_text(encoding="utf-8")
    need("clearDepthSky" in shader, "depth policy has not been identified for this capture")
    constants = np.frombuffer((sample / "warp-constants.bin").read_bytes(), "<f4")
    f32, r = depth_metrics(p, constants, crop, np.float32)
    f64, _ = depth_metrics(p, constants, crop, np.float64)
    routes, _, masks = owner_classify(p, layouts)
    history_hand_only = (p["history-mask"][..., 0] == 255) & ~masks["current_mask"]
    spatial = routes == 0
    previous_camera, current_camera = (camera(sample / (name + "-camera.bin")) for name in ("history", "target"))
    facts = struct.unpack("<9Q", (sample / "frame-facts.bin").read_bytes())
    rows = []
    # Row coverage is a geometry observation: regular holes/stripes are not
    # silently classified as a hand halo or a different underlying material.
    for row in np.flatnonzero((spatial & ~masks["current_mask"]).mean(axis=1) > .9):
        rows.append(int(row + crop[1]))
    return {
        "sample": str(sample.resolve()), "eye": int(fields["eye"]),
        "generation": int(fields["generation"]), "elapsed_ms": int(fields.get("elapsed_ms", 0)),
        "crop_xywh": list(crop), "native_world_goal": False, "quality_scored": False,
        "outside_crop": "unknown_not_analyzed", "contract": contract,
        "frame_display_time_delta_ms": (facts[8] - facts[7]) / 1e6,
        "camera": camera_difference(previous_camera, current_camera),
        "recorded_history_projection": projection_contract(previous_camera),
        "recorded_target_projection": projection_contract(current_camera),
        "warp_constants_near_far": constants[18:20].tolist(),
        "stereo_constants_near_far": np.frombuffer((sample / "stereo-constants.bin").read_bytes(), "<f4")[18:20].tolist(),
        "current_to_history_matrix_row_major": constants[52:68].reshape(4, 4).tolist(),
        "matrix_max_abs_identity_deviation": float(np.max(np.abs(constants[52:68].reshape(4, 4) - np.eye(4)))),
        "depth_float32": f32, "depth_float64": f64,
        "routes": {label: int((routes == index).sum()) for index, label in enumerate(LABELS)},
        "background_fill": {
            "spatial_fill_or_unresolved_pixels": int(spatial.sum()),
            "previous_hand_only_pixels": int(history_hand_only.sum()),
            "spatial_on_previous_hand_only_pixels": int((spatial & history_hand_only).sum()),
            "spatial_elsewhere_pixels": int((spatial & ~history_hand_only).sum()),
            "spatial_with_half_weight_valid_handfree_history": int((spatial & r["eligible"] & (r["handfree_weight"] >= .5)).sum()),
            "spatial_with_depth_disagreement_despite_handfree_history": int((spatial & r["eligible"] & (r["handfree_weight"] >= .5) & (r["weight"] < .5)).sum()),
            "rows_with_over_90pct_spatial_pixels_fullgrid_y": rows,
            "exact_spatial_donor_or_missing_stereo_source_not_certified": True,
        },
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reports = [audit(sample) for sample in sorted(args.capture.glob("sample-*-eye-*")) if sample.is_dir()]
    need(reports, "no samples")
    text = json.dumps({"native_world_goal": False, "samples": reports}, indent=2, allow_nan=False)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(text + "\n", encoding="utf-8")
    print(text)


if __name__ == "__main__":
    main()
