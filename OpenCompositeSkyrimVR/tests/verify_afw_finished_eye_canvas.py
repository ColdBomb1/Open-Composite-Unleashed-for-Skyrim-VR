"""Verify V95 replay regressions and independent camera-motion references."""
import argparse
import json
from pathlib import Path
import numpy as np
from afw_finished_eye_report import texture


def verify(root):
    rows = []
    for source in sorted((root/'gpu-origin-inputs').glob('sample-*')):
        name = source.name
        old = root/'oracle-hardware'/name
        split = root/'oracle-split-grid-hardware'/name
        # This before/after pair predates the explicit history-alpha encoding;
        # it isolates the source-grid change without hiding any pixel change.
        for file in ('finished-color.afw', 'finished-depth.afw', 'current-color.afw', 'history-color.afw'):
            assert (old/file).read_bytes() == (split/file).read_bytes(), (name, file)
        hw = texture(root/'final-hardware'/name/'finished-color.afw', 28, 'u1', 4)
        sw = texture(root/'final-warp'/name/'finished-color.afw', 28, 'u1', 4)
        assert np.isin(hw[..., 3], [0, 128, 255]).all()
        assert np.isin(sw[..., 3], [0, 128, 255]).all()
        row = dict(name=name, gridSplitBitIdentical=True,
                   hardwareWarpCoverageDifference=int(((hw[..., 3] != 0) != (sw[..., 3] != 0)).sum()))
        if (source/'history-camera-transform.bin').exists():
            actual = texture(root/'final-hardware'/name/'source-camera-motion.afw', 34, '<f2', 2).astype('f4')
            expected = texture(source/'history-camera-motion-derived.afw', 34, '<f2', 2)
            raw_error = np.abs(actual-expected.astype('f4'))
            # Matrix/ALU rounding can cross one half-float quantization step.
            # A fixed pixel epsilon is invalid for very large recorded MVs.
            bound = np.abs(np.spacing(np.abs(expected))).astype('f4')+5e-7
            assert np.isfinite(actual).all() and np.all(raw_error <= bound), name
            error = raw_error*actual.shape[0]
            row['cameraMotion'] = dict(maxPixelError=float(error.max()),
                p99PixelError=float(np.percentile(error, 99)), meanPixelError=float(error.mean()),
                withinOneHalfFloatStepPlus5eMinus7=True)
        rows.append(row)
    assert len(rows) == 8
    return dict(samples=rows, targetNativeGPUInputs=0, deployed=False,
                hardwareWarpCoverageDifference=sum(r['hardwareWarpCoverageDifference'] for r in rows))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifact_root', type=Path)
    args = parser.parse_args()
    result = verify(args.artifact_root)
    (args.artifact_root/'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result, indent=2))
