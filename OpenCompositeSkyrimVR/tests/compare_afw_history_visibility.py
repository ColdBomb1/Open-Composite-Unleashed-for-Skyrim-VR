"""CPU-only scoring of V97 history validation; native target is never GPU input."""
import argparse
import json
from pathlib import Path
import numpy as np
from audit_afw_source_canvas_capture import texture


def compare(inputs, baseline, candidate, software, output):
    rows = []
    for name in (inputs/'gpu-inputs/cases.txt').read_text().splitlines():
        before = texture(baseline/name/'finished-color.afw', (28,))
        after = texture(candidate/name/'finished-color.afw', (28,))
        warp = texture(software/name/'finished-color.afw', (28,))
        bd = texture(baseline/name/'finished-depth.afw', (41,))[:, :, 0]
        ad = texture(candidate/name/'finished-depth.afw', (41,))[:, :, 0]
        reference = texture(inputs/'cpu-reference'/name/'target-depth.afw', (41,))[:, :, 0]
        metadata = json.loads((inputs/'cpu-reference'/name/'metadata.json').read_text())
        infinity = metadata['sourceDepthFar']/(metadata['sourceDepthFar']-metadata['sourceDepthNear'])
        tolerance = 2*np.finfo(np.float32).eps+.01*np.maximum(infinity-reference, 0)
        bk, ak = before[:, :, 3] != 0, after[:, :, 3] != 0
        bad_before = bk & (np.abs(bd-reference) > tolerance)
        bad_after = ak & (np.abs(ad-reference) > tolerance)
        rejected = bk & ~ak
        current = texture(candidate/name/'current-color.afw', (28,))
        assert (candidate/name/'current-color.afw').read_bytes() == (baseline/name/'current-color.afw').read_bytes()
        assert (candidate/name/'source-camera-motion.afw').read_bytes() == (baseline/name/'source-camera-motion.afw').read_bytes()
        owned = current[:, :, 3] == 255
        assert np.array_equal(before[owned], after[owned])
        assert np.array_equal(before[owned, :3], current[owned, :3])
        assert np.isin(after[:, :, 3], [0, 128, 255]).all()
        assert not (~bk & ak).any(), (name, 'validation invented new coverage')
        assert not (~bad_before & bad_after).any(), (name, 'validation introduced wrong depth')
        rows.append(dict(name=name, pixels=int(ak.size),
                         unknownBefore=int((~bk).sum()), unknownAfter=int((~ak).sum()),
                         wrongDepthBefore=int(bad_before.sum()), wrongDepthAfter=int(bad_after.sum()),
                         rejectedHistory=int(rejected.sum()),
                         rejectedWrongDepth=int((rejected & bad_before).sum()),
                         rejectedMatchingDepth=int((rejected & ~bad_before).sum()),
                         newlyKnown=int((~bk & ak).sum()),
                         becameWrongDepth=int((~bad_before & bad_after).sum()),
                         hardwareWarpCoverageDifference=int((ak != (warp[:, :, 3] != 0)).sum()),
                         currentProjectionByteIdentical=True, fullyConfidentCurrentColorUnchanged=True,
                         cameraMotionByteIdentical=True))
    totals = {key: sum(r[key] for r in rows) for key in rows[0] if isinstance(rows[0][key], int) and not isinstance(rows[0][key], bool)}
    result = dict(cases=rows, totals=totals, targetNativeGPUInputs=0, deployed=False,
                  semanticHandMaskAvailable=False, runtimeEligible=False, performanceRepresentative=False,
                  limitation='Depth match is a visibility diagnostic, not proof of correct color or ownership. Missing source ownership and UI separation remain.')
    output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(totals, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('inputs', 'baseline', 'candidate', 'software', 'output'):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    compare(a.inputs, a.baseline, a.candidate, a.software, a.output)
