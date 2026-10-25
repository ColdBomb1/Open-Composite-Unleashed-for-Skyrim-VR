"""Diagnostic ceiling for a depth-confirmed NPC-wake output color constraint.

Uses camera-stabilized traces and FUTURE-INFORMED visibility/reference selection.
This is not a deployable filter or evidence that a causal mask can be as precise.
Current RGB bounds are the four input taps at the reprojected background point.
No SDK history is changed; the late DLSS reference is not ground truth.
"""
import argparse
import json
from pathlib import Path
import numpy as np


def run(source, destination):
    destination.mkdir(parents=True, exist_ok=True)
    rows = []
    for eye in [0, 1]:
        a = np.load(source/f'background-traces-eye{eye}.npz')
        output, late = a['output'], a['lateReference']
        age = np.arange(output.shape[0])[:, None, None]-a['firstClear'][None]+1
        covered = a['candidates'][None]&a['background']
        control = np.broadcast_to(a['controls'], age.shape)
        pair = covered[1:]&covered[:-1]&(age[1:] >= 2)&(age[1:] <= 16)
        for margin in [None, 0, 4, 8, 16]:
            bounded = output if margin is None else np.clip(output,
                a['currentColorLow'].astype('f4')-margin,
                a['currentColorHigh'].astype('f4')+margin)
            active = covered&(age >= 1)&(age <= 16)
            candidate = np.where(active[..., None], bounded, output)
            errors = np.abs(candidate-late).mean(-1)
            bins = []
            for lo, hi in [(1, 2), (3, 4), (5, 8), (9, 16), (17, 32)]:
                mask = covered&(age >= lo)&(age <= hi)
                bins.append(dict(ageFrames=[lo, hi], samples=int(mask.sum()),
                    meanLateOutputDifference=float(errors[mask].mean())))
            rows.append(dict(eye=eye, boundsMargin=margin, bins=bins,
                meanTemporalChange=float(np.abs(candidate[1:]-candidate[:-1]).mean(-1)[pair].mean()),
                # This intentionally applies bounds to controls to expose how
                # damaging false-positive classification could be.
                hypotheticalControlError=float(np.abs(bounded-late).mean(-1)[control].mean()),
                hypotheticalControlChange=float(np.abs(bounded-output).mean(-1)[control].mean()),
                activeOutputChange=float(np.abs(candidate-output).mean(-1)[active].mean())))
    result = dict(description=__doc__, rows=rows)
    (destination/'color-bounds.json').write_text(json.dumps(result, indent=2))
    for row in rows:
        print(row['eye'], row['boundsMargin'],
              [round(b['meanLateOutputDifference'], 3) for b in row['bins']],
              'temporal', round(row['meanTemporalChange'], 3),
              'control', round(row['hypotheticalControlError'], 3))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    run(args.source, args.destination)
