"""Score a past-only probe against independently generated background traces.

Late references and future visibility select scoring samples only. They are not
available to probe_causal_npc_recovery.py when it generates corrected outputs.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample


def run(capture, traces, probe):
    spec = json.loads((probe/'causal-probe.json').read_text())
    recovery = json.loads((traces/'background-recovery.json').read_text())
    rx, ry, _, _ = spec['region']
    summaries = []
    for eye in [0, 1]:
        a = np.load(traces/f'background-traces-eye{eye}.npz')
        metas = [json.loads((capture/f'frame-{f:03}/eye-{eye}.json').read_text())['dispatch'] for f in range(64)]
        ref = metas[-1]
        rw, rh = ref['renderSize']
        ow, oh = ref['outputSize']
        ix, iy, _, _ = ref['captureRegions']['input']
        ox, oy, _, _ = ref['captureRegions']['output']
        x, y, w, h = recovery['summaries'][eye]['referenceRegion']
        Y, X = np.mgrid[y:y+h, x:x+w]
        ux = (X+ox+.5)/ow+ref['rasterJitterPixels'][0]/rw
        uy = (Y+oy+.5)/oh+ref['rasterJitterPixels'][1]/rh
        depth = load(capture/f'frame-063/eye-{eye}-depth.afwtex')[:, :, 0]
        z = depth[np.floor(uy*rh-iy).astype(int), np.floor(ux*rw-ix).astype(int)]
        v = np.stack([ux*2-1, 1-uy*2, z, np.ones_like(z)]).reshape(4, -1)
        inverse = np.linalg.inv(np.array(ref['currentVP']).reshape(4, 4).T)
        corrected, active = [], []
        for f, m in enumerate(metas):
            shift = np.eye(4)
            shift[:3, 3] = np.array(ref['currentOrigin'])-m['currentOrigin']
            t = (np.array(m['currentVP']).reshape(4, 4).T@shift@inverse@v).reshape(4, *X.shape)
            px = (t[0]/t[3]*.5+.5-m['rasterJitterPixels'][0]/rw)*ow-.5-ox-rx
            py = (.5-t[1]/t[3]*.5-m['rasterJitterPixels'][1]/rh)*oh-.5-oy-ry
            output = load(probe/f'frame-{f:03}-eye-{eye}.afwtex')
            assert (px >= 0).all() and (py >= 0).all() and (px < output.shape[1]-1).all() and (py < output.shape[0]-1).all()
            corrected.append(np.stack([sample(output[..., c], px, py) for c in range(3)], -1).astype('f4'))
            mask = np.load(probe/f'masks-{f:03}-eye-{eye}.npz')['age'] > 0
            active.append(sample(mask.astype('f4'), px, py))
        corrected, active = np.array(corrected), np.array(active)
        age = np.arange(64)[:, None, None]-a['firstClear'][None]+1
        covered = a['candidates'][None]&a['background']
        controls = np.broadcast_to(a['controls'], age.shape)
        pairs = covered[1:]&covered[:-1]&(age[1:] >= 2)&(age[1:] <= 16)
        for name, output in [('baseline', a['output']), ('causal', corrected)]:
            error = np.abs(output-a['lateReference']).mean(-1)
            bins = []
            for lo, hi in [(1, 2), (3, 4), (5, 8), (9, 16), (17, 32)]:
                mask = covered&(age >= lo)&(age <= hi)
                bins.append(dict(ageFrames=[lo, hi], samples=int(mask.sum()),
                    meanLateOutputDifference=float(error[mask].mean()),
                    activeFraction=float((active[mask] > .01).mean())))
            summaries.append(dict(eye=eye, variant=name, bins=bins,
                meanTemporalChange=float(np.abs(output[1:]-output[:-1]).mean(-1)[pairs].mean()),
                neverCoveredDifference=float(error[controls].mean()),
                neverCoveredModification=float(np.abs(output-a['output']).mean(-1)[controls].mean()),
                neverCoveredActiveFraction=float((active[controls] > .01).mean())))
        np.savez_compressed(probe/f'scored-traces-eye{eye}.npz', corrected=corrected, active=active)
    (probe/'score.json').write_text(json.dumps(dict(description=__doc__, summaries=summaries), indent=2))
    for r in summaries:
        print(r['eye'], r['variant'], [round(b['meanLateOutputDifference'], 3) for b in r['bins']],
              'temporal', round(r['meanTemporalChange'], 4), 'control modification', round(r['neverCoveredModification'], 5))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('capture', type=Path)
    p.add_argument('traces', type=Path)
    p.add_argument('probe', type=Path)
    a = p.parse_args()
    run(a.capture, a.traces, a.probe)
