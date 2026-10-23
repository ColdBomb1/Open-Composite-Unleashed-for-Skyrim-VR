"""Score AFW replay output against withheld native data; never synthesizes inputs.

Usage: python afw_quality_metrics.py capture baseline-output candidate-output
Requires numpy. AFWTEX reader honors the recorded header and channel type.
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np


def load(path):
    with Path(path).open('rb') as f:
        magic, version, header, width, height, fmt, bpp, row = struct.unpack('<8s7I', f.read(36))
        assert magic.startswith(b'AFWTEX1') and version == 1
        dtype, channels = {2: ('<f4', 4), 28: ('u1', 4), 29: ('u1', 4), 34: ('<f2', 2),
                           41: ('<f4', 1), 42: ('<u4', 1), 62: ('u1', 1)}[fmt]
        assert row == width * bpp and bpp == np.dtype(dtype).itemsize * channels
        f.seek(header)
        result = np.frombuffer(f.read(), dtype=dtype)
        return result.reshape((height, width, channels))


def compare(capture, baseline, candidate):
    native = load(capture / 'native_target_color.afwtex')[..., :3].astype(np.float32)
    base = load(baseline / 'color.afwtex')[..., :3].astype(np.float32)
    test = load(candidate / 'color.afwtex')[..., :3].astype(np.float32)
    ownership = load(baseline / 'ownership.afwtex')[..., 0]
    candidate_ownership = load(candidate / 'ownership.afwtex')[..., 0]
    h, w = ownership.shape
    interior = np.zeros((h, w), bool)
    interior[int(h*.02):int(h*.98), int(w*.02):int(w*.98)] = True
    native_depth = load(capture / 'native_target_depth.afwtex')[..., 0]
    valid_native_depth = native_depth.shape == (h, w) and bool(np.ptp(native_depth) > 1e-6)
    if valid_native_depth:
        edge = np.zeros((h, w), bool)
        # Raw-depth jump: a diagnostic ROI, not a shader threshold.
        edge[:, 1:] |= np.abs(np.diff(native_depth, axis=1)) > .001
        edge[1:] |= np.abs(np.diff(native_depth, axis=0)) > .001
        for _ in range(3):
            edge = edge | np.roll(edge, 1, 0) | np.roll(edge, -1, 0) | np.roll(edge, 1, 1) | np.roll(edge, -1, 1)
        edge &= interior
    else:
        edge = np.zeros((h, w), bool)
    regions = {'all': np.ones((h, w), bool), 'interior': interior,
               'depth_edges': edge, 'current_body': (ownership & 8) != 0,
               'world': ((ownership & 2) != 0) & ((ownership & 8) == 0),
               'unfilled': (ownership & 10) == 0}
    regions['world_depth_edges'] = regions['world'] & edge
    regions['world_interior_nonedge'] = regions['world'] & interior & ~edge
    report = {'ownership_changed_pixels': int(np.count_nonzero(ownership != candidate_ownership)),
              'native_depth_usable': valid_native_depth}
    for name, mask in regions.items():
        if not mask.any():
            continue
        a, b = np.abs(base[mask] - native[mask]), np.abs(test[mask] - native[mask])
        report[name] = {'pixels': int(mask.sum()), 'base_MAE': float(a.mean()),
                        'candidate_MAE': float(b.mean()), 'candidate_p99': float(np.percentile(b, 99)),
                        'changed_pixels': int(np.any(base[mask] != test[mask], axis=1).sum())}
    base_depth = load(baseline / 'depth.afwtex')
    test_depth = load(candidate / 'depth.afwtex')
    report['depth_bitwise_unchanged'] = bool(np.array_equal(base_depth, test_depth))
    report['motion_bitwise_unchanged'] = bool(np.array_equal(load(baseline / 'motion.afwtex'), load(candidate / 'motion.afwtex')))
    if valid_native_depth:
        # Expose existing late-color/depth mismatch, especially at repaired holes.
        for name in ('current_body', 'world', 'world_depth_edges', 'world_interior_nonedge', 'unfilled'):
            mask = regions[name]
            if mask.any():
                base_error = np.abs(base_depth[..., 0][mask] - native_depth[mask])
                test_error = np.abs(test_depth[..., 0][mask] - native_depth[mask])
                report[name]['base_native_depth_MAE'] = float(base_error.mean())
                report[name]['candidate_native_depth_MAE'] = float(test_error.mean())
                report[name]['base_native_depth_abs_error_gt_001_fraction'] = float((base_error > .001).mean())
                report[name]['native_depth_abs_error_gt_001_fraction'] = float(
                    (test_error > .001).mean())
    return report


if __name__ == '__main__':
    print(json.dumps(compare(*map(Path, sys.argv[1:4])), indent=2))
