"""Independent depth-selected NPC photometric check of residual-motion gain.

Diagnostic only: does not change any supplied motion. Full costs include failed
depth matches rather than selecting a different favorable subset per gain.
Animation, aliasing, lighting and occlusion prevent treating the best gain as
a calibrated motion correction without further evidence.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from prepare_temporal_motion_probe import load
from probe_causal_npc_recovery import linear, project
from analyze_npc_roi_inputs import erode
from check_temporal_image_alignment import sample


def run(source, destination):
    if source.name != 'NativeROI-20261025-082530-440388937':
        raise ValueError('Review depth-selected region before reuse')
    destination.mkdir(parents=True, exist_ok=True)
    rows = []
    gains = [0, .5, .75, 1, 1.25, 1.5, 2]
    for eye in [0, 1]:
        frames = []
        for folder in sorted(source.glob('frame-*')):
            m = json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            frames.append(dict(meta=m, **{kind: load(folder/f'eye-{eye}-{kind}.afwtex')
                                         for kind in ['color', 'depth', 'raw_motion']}))
        for f in range(8, 64, 4):
            a = frames[f]
            m = a['meta']
            rw, rh = m['renderSize']
            ix, iy, _, _ = m['captureRegions']['input']
            y, x = np.mgrid[507:539, 450:495]
            z = a['depth'][y, x, 0]
            d = linear(z, m)
            selected = erode((d > 3900)&(d < 4180))
            x, y, z = x[selected], y[selected], z[selected]
            current = a['color'][y, x, :3].astype('f4')
            for span in [1, 4, 8]:
                for gain in gains:
                    px, py = x.astype(float), y.astype(float)
                    for t in range(f, f-span, -1):
                        b = frames[t]
                        bz = sample(b['depth'][..., 0], px, py)
                        ux, uy = (px+ix+.5)/rw, (py+iy+.5)/rh
                        bx, by, _, _ = project(ux, uy, bz, b['meta'])
                        camera = np.stack([bx-ux, by-uy], -1)
                        native = np.stack([sample(b['raw_motion'][..., c], px, py) for c in range(2)], -1)
                        motion = camera+gain*(native-camera)
                        px += motion[:, 0]*rw
                        py += motion[:, 1]*rh
                    b = frames[f-span]
                    old = np.stack([sample(b['color'][..., c], px, py) for c in range(3)], -1)
                    oldz = sample(b['depth'][..., 0], px, py)
                    match = np.abs(linear(oldz, b['meta'])-linear(z, m)) < linear(z, m)*.03
                    error = np.minimum(np.abs(current-old), 40).mean(-1)
                    error = np.where(match, error, 40)
                    rows.append(dict(eye=eye, frame=f, span=span, gain=gain, samples=int(x.size),
                                     depthMatches=int(match.sum()), totalError=float(error.sum())))
    summaries = []
    for eye in [0, 1]:
        for span in [1, 4, 8]:
            summary = dict(eye=eye, span=span, gains=[])
            for gain in gains:
                r = [v for v in rows if v['eye']==eye and v['span']==span and v['gain']==gain]
                summary['gains'].append(dict(gain=gain, meanCost=sum(v['totalError'] for v in r)/sum(v['samples'] for v in r)))
            summaries.append(summary)
    (destination/'gain-results.json').write_text(json.dumps(dict(description=__doc__, summaries=summaries, rows=rows), indent=2))
    print(json.dumps(summaries, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    a = p.parse_args()
    run(a.source, a.destination)
