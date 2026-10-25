"""Real K comparison of an omitted wind term versus complete surface motion.

Synthetic thin branches oscillate rigidly, with a simultaneous camera strafe.
This isolates the missing previous-wind term; it is not Skyrim geometry, a
simulation of its exact wind function, or a prediction of in-game improvement.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from probe_npc_motion_footprint import W, H, OW, OH, N, halton, rgba, save
from probe_thin_sky_motion import geometry, sky_extend, WIDTHS, SPEED
from prepare_temporal_motion_probe import load


def wind(frame):
    return 3.5*np.sin(2*np.pi*frame/32)


def prepare(root):
    root.mkdir(parents=True, exist_ok=True)
    jobs = {key: ['OCU_NATIVE_REPLAY 2 1'] for key in ['missing', 'complete']}
    y, x = np.mgrid[:H, :W]
    Y, X = np.mgrid[:OH, :OW]
    ix = np.minimum(((2*X+1)*W)//(2*OW), W-1)
    iy = np.minimum(((2*Y+1)*H)//(2*OH), H-1)
    phase = int(8*(OW/W)**2+.5)
    for f in range(N):
        folder = root/f'frame-{f:03}'
        folder.mkdir(exist_ok=True)
        jx, jy = halton(f%phase+1, 2), halton(f%phase+1, 3)
        color, depth, owner = geometry((x+.5-jx)*OW/W-wind(f), (y+.5-jy)*OH/H, f)
        save(folder/'color.afwtex', rgba(color), 28)
        save(folder/'depth.afwtex', depth.astype('<f4'), 41)
        truth = np.zeros((OH, OW))
        for sy in range(4):
            for sx in range(4):
                truth += geometry(X+(sx+.5)/4-wind(f), Y+(sy+.5)/4, f)[0]/16
        save(folder/'truth.afwtex', rgba(truth), 28)
        for key in jobs:
            speed = SPEED+(wind(f)-wind(f-1) if key == 'complete' else 0)
            mv = np.zeros((H, W, 2), dtype='<f2')
            mv[..., 0] = np.where(owner != 0, -speed/OW, 0)
            save(folder/f'{key}-raw.afwtex', mv, 34)
            high = sky_extend(depth[iy, ix], mv[iy, ix], 4)
            save(folder/f'{key}.afwtex', high.astype('<f2'), 34)
            for eye in [0, 1]:
                row = [f, eye, W, H, OW, OH, 13, 350000, 1.7, 16, jx, jy, OW, OH, int(f == 0), 0]
                paths = [folder/f'{name}.afwtex' for name in ['color', 'depth', key, key+'-raw', 'truth']]
                jobs[key].append(' '.join(map(str, row))+' '+' '.join('"'+p.resolve().as_posix()+'"' for p in paths))
    for key, lines in jobs.items():
        (root/f'{key}-jobs.txt').write_text('\n'.join(lines)+'\n')
    (root/'provenance.json').write_text(json.dumps(dict(description=__doc__,
        amplitudeOutputPixels=3.5, periodFrames=32, cameraOutputPixelsPerFrame=SPEED,
        skyExtensionRadius=4, widths=WIDTHS, frames=N, reference='4x4 analytic coverage'), indent=2))


def analyze(root):
    Y, X = np.mgrid[:OH, :OW]
    rows = []
    for key in ['missing', 'complete']:
        totals = {metric: [0., 0] for metric in ['foregroundMAE', 'lostCoverage', 'skyDarkResidue']}
        for f in range(24, N):
            truth = load(root/f'frame-{f:03}/truth.afwtex')[..., 0].astype('f4')
            out = load(root/f'k-{key}-crop-frame{f}-eye0.afwtex')[..., 0].astype('f4')
            region = np.zeros(X.shape, dtype=bool)
            for i in range(len(WIDTHS)):
                region |= ((Y > 45+i*62-30)&(Y < 45+i*62+25)&
                           (X > 120+f*SPEED+wind(f))&(X < 520+f*SPEED+wind(f)))
            fg, bg = region&(truth < 199), region&(truth == 200)
            metrics = dict(foregroundMAE=np.abs(out-truth)[fg],
                           lostCoverage=np.maximum(out-truth, 0)[fg],
                           skyDarkResidue=np.maximum(truth-out, 0)[bg])
            for name, values in metrics.items():
                totals[name][0] += float(values.sum())
                totals[name][1] += values.size
        rows.append(dict(variant=key, metrics={k: s/n for k, (s, n) in totals.items()}))
    (root/'results.json').write_text(json.dumps(rows, indent=2))
    print(json.dumps(rows, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode', choices=['prepare', 'analyze'])
    p.add_argument('directory', type=Path)
    args = p.parse_args()
    globals()[args.mode](args.directory)
