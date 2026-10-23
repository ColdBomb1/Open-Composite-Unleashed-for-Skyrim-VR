"""Test the installed Utility OFFSET_DEPTH +5 hypothesis on recorded patches.

Diagnostic only: no fitted constants, terrain/material classification, runtime
correction, or native-world goal. A single affine conversion is NOT valid for a
mixed depth buffer. The fixed patches predate discovery of OFFSET_DEPTH.
"""
import argparse
import json
from pathlib import Path

import numpy as np

from afw_hand_trail_audit import load, need
from afw_parallax_capture_audit import camera, projection_contract
from afw_depth_domain_fit import gather_depth, erode


def undo_clip_z_offset(depth, projection, offset, viewport_min=0., viewport_max=1.):
    """Invert z_clip += offset for conventional LH D3D perspective, w=view_z.

    This requires producer identity. Do NOT apply to hands, sky, other geometry,
    or arbitrary depth maps just because their raw depths look similar.
    """
    p = np.asarray(projection, dtype=float)
    need(p.shape == (4, 4) and np.isfinite(p).all(), "invalid projection")
    extra = p.copy()
    for r, c in ((0, 0), (1, 1), (2, 0), (2, 1), (2, 2), (2, 3), (3, 2)):
        extra[r, c] = 0
    need(np.max(np.abs(extra)) < 1e-5 and abs(p[2, 3] - 1) < 1e-5
         and p[2, 2] > 1 and p[3, 2] < 0, "unsupported projection form")
    need(np.isfinite([offset, viewport_min, viewport_max]).all()
         and 0 <= viewport_min < viewport_max <= 1, "invalid offset or viewport")
    a, b = p[2, 2], p[3, 2]
    need(b + offset < -1e-6, "offset makes inverse singular or changes depth ordering")
    scale = viewport_max - viewport_min
    ndc = (np.asarray(depth, dtype=float) - viewport_min) / scale
    return viewport_min + scale * (a + (ndc - a) * b / (b + offset))


def analyze(sample):
    sample = Path(sample)
    f, layouts, planes, crop = load(sample)
    constants = np.fromfile(sample / "warp-constants.bin", dtype="<f4")
    need(constants.size == 128 and np.array_equal(constants[126:128], [1, 1]),
         "not a native history-first capture")
    contract = projection_contract(camera(sample / "target-camera.bin"))
    need(contract["conventional_lh_d3d_projection"], "unsupported camera")
    projection = np.asarray(contract["projection_row_major"])
    expected, history, valid, _ = gather_depth(planes, constants, crop)
    modified = planes.copy()
    modified["target-depth"] = planes["target-depth"].astype(float).copy()
    modified["target-depth"][..., 0] = undo_clip_z_offset(
        planes["target-depth"][..., 0], projection, 5.)
    candidate, candidate_history, candidate_valid, _ = gather_depth(modified, constants, crop)

    # Exactly the previously recorded shift-challenge patch for this eye.
    # No post-hoc depth fit or residual-selected pixel mask.
    eye = int(f["eye"])
    need(eye in (0, 1) and crop[2:] == (1280, 1280), "unsupported capture grid")
    sx, sy = (768 if eye == 0 else 256), 256
    region = np.zeros(valid.shape, bool)
    region[sy:sy+256, sx:sx+256] = True
    shared = region & valid & candidate_valid & erode(planes["target-mask"][..., 0] == 0)
    need(shared.any(), "no shared four-tap world pixels")

    def error(a, b):
        delta = (a - b)[shared]
        return {"rms_raw_depth": float(np.sqrt(np.mean(delta**2))),
                "p99_abs_raw_depth": float(np.quantile(np.abs(delta), .99))}

    return {"sample": str(sample.resolve()), "eye": eye,
            "fullgrid_xywh": [crop[0]+sx, crop[1]+sy, 256, 256],
            "shared_four_tap_world_pixels": int(shared.sum()),
            "projection_a": float(projection[2, 2]), "projection_b": float(projection[3, 2]),
            "hypothesized_clip_z_offset": 5., "constants_fitted_to_capture": False,
            "assumed_viewport_min_max": [0., 1.],
            "viewport_not_recorded_in_this_older_capture": True,
            "baseline": error(expected, history),
            "offset5_hypothesis": error(candidate, candidate_history),
            "producer_or_material_identity_proven": False, "native_world_goal": False,
            "not_a_proposed_global_runtime_correction": True}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reports = [analyze(p) for p in sorted(args.capture.glob("sample-*-eye-*")) if p.is_dir()]
    need(reports, "no capture samples")
    report = json.dumps({"samples": reports}, indent=2, allow_nan=False)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(report + "\n", encoding="utf-8")
    print(report)
