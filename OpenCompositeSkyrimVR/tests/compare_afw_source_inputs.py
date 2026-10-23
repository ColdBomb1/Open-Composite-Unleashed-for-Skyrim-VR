"""Measure V98 historical player exclusion; native target remains CPU-only."""
import argparse
import json
from pathlib import Path
import numpy as np
from audit_afw_source_canvas_capture import texture


def compare(inputs, baseline, candidate, software, output):
    manifest = json.loads((inputs/'manifest.json').read_text())
    assert manifest['schema'] == 98 and manifest['worldUISeparated'] and manifest['semanticHandMaskAvailable']
    rows = []
    for name in (inputs/'gpu-inputs/cases.txt').read_text().splitlines():
        before = texture(baseline/name/'finished-color.afw', (28,))
        after = texture(candidate/name/'finished-color.afw', (28,))
        warp = texture(software/name/'finished-color.afw', (28,))
        bd = texture(baseline/name/'finished-depth.afw', (41,))[:, :, 0]
        ad = texture(candidate/name/'finished-depth.afw', (41,))[:, :, 0]
        ref = inputs/'cpu-reference'/name
        reference = texture(ref/'target-depth.afw', (41,))[:, :, 0]
        player = texture(ref/'target-player-mask.afw', (62,))[:, :, 0] != 0
        metadata = json.loads((ref/'metadata.json').read_text())
        infinity = metadata['sourceDepthFar']/(metadata['sourceDepthFar']-metadata['sourceDepthNear'])
        tolerance = 2*np.finfo(np.float32).eps+.01*np.maximum(infinity-reference, 0)
        bk, ak = before[:, :, 3] != 0, after[:, :, 3] != 0
        bad_before = bk & (np.abs(bd-reference) > tolerance)
        bad_after = ak & (np.abs(ad-reference) > tolerance)
        current = texture(candidate/name/'current-color.afw', (28,))
        for leaf in ('current-color.afw', 'source-camera-motion.afw'):
            assert (candidate/name/leaf).read_bytes() == (baseline/name/leaf).read_bytes(), (name, leaf)
        owned = current[:, :, 3] == 255
        assert np.array_equal(before[owned], after[owned])
        assert np.isin(after[:, :, 3], [0, 128, 255]).all()
        assert not list((inputs/'gpu-inputs'/name).glob('target-*'))
        def score(region):
            return dict(pixels=int(region.sum()), unknownBefore=int((region & ~bk).sum()), unknownAfter=int((region & ~ak).sum()),
                        wrongDepthBefore=int((region & bad_before).sum()), wrongDepthAfter=int((region & bad_after).sum()),
                        becameWrongDepth=int((region & ~bad_before & bad_after).sum()),
                        ceasedWrongDepth=int((region & bad_before & ~bad_after).sum()),
                        newlyKnown=int((region & ~bk & ak).sum()), lostCoverage=int((region & bk & ~ak).sum()))
        rows.append(dict(name=name, all=score(np.ones_like(ak)), observedPlayerLighting=score(player),
                         outsideObservedPlayerLighting=score(~player),
                         hardwareWarpCoverageDifference=int((ak != (warp[:, :, 3] != 0)).sum()),
                         currentProjectionByteIdentical=True, fullyConfidentCurrentColorUnchanged=True, cameraMotionByteIdentical=True))
    totals = {region: {k: sum(r[region][k] for r in rows) for k in rows[0][region]}
              for region in ('all', 'observedPlayerLighting', 'outsideObservedPlayerLighting')}
    result = dict(cases=rows, totals=totals, targetNativeGPUInputs=0, deployed=False,
                  semanticMaskScope='observed-player-lighting', worldUISeparated=True, runtimeEligible=False, performanceRepresentative=False,
                  limitation='Native masks and depth are scoring references only. Depth agreement is not proof of correct color. Newly wrong-depth pixels and lost coverage are reported, not assumed absent.')
    output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(totals, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('inputs', 'baseline', 'candidate', 'software', 'output'):
        p.add_argument(name, type=Path)
    a = p.parse_args()
    compare(a.inputs, a.baseline, a.candidate, a.software, a.output)
