"""Crop-only CPU reconstruction of captured native history depth rejection.

No pixels outside the recorded crop are read or inferred. This is not an exact
GPU replay: float32 evaluation and high precision are both reported because HLSL
may fuse matrix products. A native-world reference is absent.
"""
import argparse
import json
from pathlib import Path

import numpy as np

from afw_hand_trail_audit import load, need


def project_depth(depth, constants, crop, dtype):
    x, y, width, height = crop
    fw, fh = constants[16:18].astype(dtype)
    yy, xx = np.indices((height, width), dtype=dtype)
    uv = np.stack(((xx + x + dtype(.5)) / fw,
                   (yy + y + dtype(.5)) / fh), -1)
    clip = np.concatenate((uv[..., :1] * 2 - 1, 1 - uv[..., 1:] * 2,
                           depth[..., None].astype(dtype),
                           np.ones((height, width, 1), dtype=dtype)), -1)
    matrix = constants[52:68].reshape(4, 4).T.astype(dtype)
    # Explicit mul/add operations; runtime compiler may instead use fused MAD.
    mapped = sum((clip[..., j, None] * matrix[:, j] for j in range(4)),
                 np.zeros_like(clip))
    ndc = mapped[..., :3] / mapped[..., 3:]
    previous_uv = np.stack((ndc[..., 0] * dtype(.5) + dtype(.5),
                            dtype(.5) - ndc[..., 1] * dtype(.5)), -1)
    return previous_uv, ndc[..., 2], mapped[..., 3]


def stats(a, mask):
    v = a[mask]
    return dict(zip(('min', 'p01', 'median', 'p99', 'max'),
                    map(float, np.quantile(v, [0, .01, .5, .99, 1])))) if v.size else None


def classify(p, constants, crop, dtype=np.float32, policy='original'):
    x, y, width, height = crop
    d = p['target-depth'][..., 0].astype(dtype)
    uv, expected, w = project_depth(d, constants, crop, dtype)
    coords = uv * constants[16:18].astype(dtype) - dtype(.5)
    base = np.floor(coords).astype(np.int64)
    frac = coords - base
    # Require all four taps in the recorded crop, even if a tap weight is zero.
    interior = ((base[..., 0] >= x) & (base[..., 0] + 1 < x + width)
                & (base[..., 1] >= y) & (base[..., 1] + 1 < y + height))
    world = p['target-mask'][..., 0] == 0
    input_valid = np.isfinite(d) & (d >= 0) & (d <= 1)
    project_valid = np.isfinite(uv).all(-1) & np.isfinite(expected) & np.isfinite(w) & (w > .000001)
    uv_valid = (uv >= 0).all(-1) & (uv < 1).all(-1)
    z_valid = (expected >= 0) & (expected <= 1)
    compare_z = expected.copy()
    if policy == 'sky_clamp':
        sky = d == 1
        compare_z[sky] = np.clip(compare_z[sky], 0, 1)
        z_valid[sky] = expected[sky] >= 0
    tolerance = dtype(1.1920928955078125e-7) + dtype(.01) * np.maximum(1 - compare_z, 0)
    weight = np.zeros_like(d)
    handfree_weight = np.zeros_like(d)
    depth_bad_weight = np.zeros_like(d)
    sky_tap_weight = np.zeros_like(d)
    for oy in range(2):
        for ox in range(2):
            qx = np.clip(base[..., 0] + ox - x, 0, width - 1)
            qy = np.clip(base[..., 1] + oy - y, 0, height - 1)
            z = p['history-depth'][qy, qx, 0].astype(dtype)
            color_finite = np.isfinite(p['history-color'][qy, qx]).all(-1)
            handfree = p['history-mask'][qy, qx, 0] == 0
            valid = handfree & np.isfinite(z) & (z >= 0) & (z <= 1) & color_finite
            agreement = np.abs(z - compare_z) <= tolerance
            if policy in ('sky_identity', 'sky_bounded'):
                # Diagnostic only: sky->sky comparisons ignore finite-far Z.
                agreement = np.where(d == 1, z == 1, agreement)
                clear_valid = np.abs(expected - 1) <= 4 * dtype(1.1920928955078125e-7) if policy == 'sky_bounded' else expected >= 0
                z_valid = np.where(d == 1, clear_valid, z_valid)
            bw = (frac[..., 0] if ox else 1 - frac[..., 0]) * (frac[..., 1] if oy else 1 - frac[..., 1])
            weight += np.where(valid & agreement, bw, 0)
            handfree_weight += np.where(valid, bw, 0)
            depth_bad_weight += np.where(valid & ~agreement, bw, 0)
            sky_tap_weight += np.where(valid & (z == 1), bw, 0)
    eligible = interior & world
    accepted = eligible & input_valid & project_valid & uv_valid & z_valid & (weight >= .5)
    return locals()


def audit(sample):
    fields, layouts, p, crop = load(sample)
    constants = np.frombuffer((sample / 'warp-constants.bin').read_bytes(), '<f4')
    need(constants.size == 128 and np.array_equal(constants[16:18], [int(fields['full_width']), int(fields['full_height'])]), 'constant grid mismatch')
    need(np.array_equal(constants[126:128], [1, 1]), 'not active native history-first')
    f = classify(p, constants, crop)
    precise = classify(p, constants, crop, np.float64)
    actual = p['after-history'][..., 3] > .5
    eligible = f['eligible']
    sky = eligible & (f['d'] == 1)
    solid = eligible & (f['d'] < 1)
    rejected = eligible & ~actual
    categories = {}
    for name, region in [('world_interior', eligible), ('clear_depth_sky', sky), ('nonclear_depth_geometry', solid)]:
        categories[name] = {
            'pixels': int(region.sum()), 'actual_accepted': int((region & actual).sum()),
            'cpu_f32_accepted': int((region & f['accepted']).sum()),
            'cpu_f64_accepted': int((region & precise['accepted']).sum()),
            'cpu_f32_vs_actual_mismatch': int((region & (f['accepted'] != actual)).sum()),
            'cpu_f64_vs_actual_mismatch': int((region & (precise['accepted'] != actual)).sum()),
            'projected_depth_gt_one': int((region & (f['expected'] > 1)).sum()),
            'projected_depth_lt_zero': int((region & (f['expected'] < 0)).sum()),
            'expected_depth_minus_one': stats(f['expected'] - 1, region),
            'rejected_with_half_handfree_history_footprint': int((region & rejected & (f['handfree_weight'] >= .5)).sum()),
            'rejected_with_half_clear_depth_history_footprint': int((region & rejected & (f['sky_tap_weight'] >= .5)).sum()),
            'valid_projected_z_but_insufficient_depth_agreement': int((region & f['z_valid'] & (f['weight'] < .5)).sum()),
        }
    counterfactuals = {}
    for policy in ('sky_clamp', 'sky_identity', 'sky_bounded'):
        alt = classify(p, constants, crop, policy=policy)
        counterfactuals[policy] = {
            'interior_additionally_accepted': int((alt['accepted'] & ~f['accepted']).sum()),
            'interior_previously_accepted_lost': int((f['accepted'] & ~alt['accepted']).sum()),
            'currently_rejected_sky_with_available_history_recovered': int((alt['accepted'] & sky & ~actual).sum()),
            'no_native_world_goal': True,
        }
    return {
        'sample': str(sample), 'crop_xywh': list(crop), 'outside_crop': 'unknown_not_analyzed',
        'native_world_goal': False, 'method': 'CPU float32 explicit mul/add plus float64 comparison, not GPU-exact replay',
        'matrix_column_vector': constants[52:68].reshape(4, 4).T.tolist(),
        'interior_world_omitted_due_to_uncaptured_footprint': int(((p['target-mask'][..., 0] == 0) & ~f['interior']).sum()),
        'categories': categories, 'counterfactuals_not_production_fixes': counterfactuals,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    reports = [audit(sample) for sample in sorted(args.capture.glob('sample-*-eye-*'))]
    text = json.dumps({'samples': reports}, indent=2)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text + '\n', encoding='utf-8')
    print(text)


if __name__ == '__main__':
    main()
