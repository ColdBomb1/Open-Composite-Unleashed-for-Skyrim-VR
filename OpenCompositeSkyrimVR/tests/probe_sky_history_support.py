"""Offline rejection test: require previous raster coverage for sky extension.

Uses the existing analytic thin-sky sequence (flat foreground depth). The
previous-depth test is ONLY visibility support, not general world-depth
reprojection. No runtime files or live game settings are changed.
"""
import argparse
import json
from pathlib import Path
import shlex

import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from probe_npc_motion_footprint import save


def prepare(source, destination):
    destination.mkdir(parents=True, exist_ok=True)
    lines = (source/'sky4-jobs.txt').read_text().splitlines()
    jobs = {k: [lines[0]] for k in ['point', 'bilinear']}
    previous_jitter = None
    counts = []
    for index in range(0, len(lines)-1, 2):
        row = shlex.split(lines[index+1])
        frame, _, w, h, ow, oh = map(int, row[:6])
        jitter = np.array(list(map(float, row[10:12])))
        folder = source/f'frame-{frame:03}'
        sky = load(folder/'sky4.afwtex')
        tight = load(folder/'tight.afwtex')
        changed = np.any(sky != tight, axis=-1)
        Y, X = np.mgrid[:oh, :ow]
        for mode in jobs:
            supported = np.zeros((oh, ow), dtype=bool)
            if frame:
                z = load(source/f'frame-{frame-1:03}/depth.afwtex')[:, :, 0]
                # Current output raster -> previous input raster. Supplied UV
                # vectors exclude jitter, so add the raster jitter difference.
                px = (X+.5)*w/ow-.5+sky[:, :, 0].astype('f4')*w+previous_jitter[0]-jitter[0]
                py = (Y+.5)*h/oh-.5+sky[:, :, 1].astype('f4')*h+previous_jitter[1]-jitter[1]
                if mode == 'point':
                    ix, iy = np.floor(px+.5).astype(int), np.floor(py+.5).astype(int)
                    supported = z[np.clip(iy, 0, h-1), np.clip(ix, 0, w-1)] < 1
                else:
                    ix, iy = np.floor(px).astype(int), np.floor(py).astype(int)
                    for dy in [0, 1]:
                        for dx in [0, 1]:
                            supported |= z[np.clip(iy+dy, 0, h-1), np.clip(ix+dx, 0, w-1)] < 1
                supported &= (px >= 0)&(px < w-1)&(py >= 0)&(py < h-1)
            result = np.where((changed&supported)[:, :, None], sky, tight)
            path = destination/f'{mode}-{frame:03}.afwtex'
            save(path, result.astype('<f2'), 34)
            counts.append(dict(frame=frame, mode=mode, extended=int(changed.sum()),
                               retained=int((changed&supported).sum())))
            for eye in [0, 1]:
                values = shlex.split(lines[index+1+eye])
                values[18] = path.resolve().as_posix()
                jobs[mode].append(' '.join(values[:16])+' '+' '.join('"'+s+'"' for s in values[16:]))
        previous_jitter = jitter
    for mode, rows in jobs.items():
        (destination/f'{mode}-jobs.txt').write_text('\n'.join(rows)+'\n')
    (destination/'provenance.json').write_text(json.dumps(dict(description=__doc__,
        source=str(source.resolve()), counts=counts), indent=2))


def analyze(source, destination):
    modes = {'tight': source/'k-tight', 'sky4': source/'k-sky4',
             'point': destination/'k-point', 'bilinear': destination/'k-bilinear'}
    accum = {}
    for frame in range(24, 48):
        truth = load(source/f'frame-{frame:03}/truth.afwtex')[:, :, 0].astype('f4')
        Y, X = np.mgrid[:truth.shape[0], :truth.shape[1]]
        for mode, prefix in modes.items():
            output = load(Path(str(prefix)+f'-crop-frame{frame}-eye0.afwtex'))[:, :, 0].astype('f4')
            for i, width in enumerate([.4, .7, 1., 1.5, 2.5]):
                region = (Y > 45+i*62-30)&(Y < 45+i*62+25)&(X > 120+frame*.7)&(X < 520+frame*.7)
                fg, bg = region&(truth < 199), region&(truth == 200)
                metrics = {'foregroundMAE': np.abs(output-truth)[fg],
                    'lostCoverage': np.maximum(output-truth, 0)[fg],
                    'skyDarkResidue': np.maximum(truth-output, 0)[bg]}
                # Inspect free twig tips separately; global sky averages can
                # hide the exact artifact reported by the user.
                tips = np.zeros(truth.shape, dtype=bool)
                for anchor in [140, 220, 300, 380, 460]:
                    tx = anchor+36+frame*.7
                    ty = 45+i*62+.045*(anchor-300)-.6*36
                    tips |= (np.abs(X-tx) < 5)&(np.abs(Y-ty) < 5)
                metrics['tipSkyResidue'] = np.maximum(truth-output, 0)[tips&bg]
                for metric, values in metrics.items():
                    key = mode, width, metric
                    total, count = accum.get(key, (0., 0))
                    accum[key] = total+float(values.sum()), count+values.size
    rows = [dict(mode=m, width=w, metric=k, samples=n, mean=total/n)
            for (m, w, k), (total, n) in accum.items()]
    (destination/'results.json').write_text(json.dumps(rows, indent=2))
    for mode in modes:
        pooled = {}
        for metric in ['foregroundMAE', 'lostCoverage', 'skyDarkResidue', 'tipSkyResidue']:
            matches = [v for k, v in accum.items() if k[0] == mode and k[2] == metric]
            pooled[metric] = round(sum(v[0] for v in matches)/sum(v[1] for v in matches), 3)
        print(mode, pooled)
    sheet = Image.new('RGB', (640*4, 390), (25, 25, 25))
    draw = ImageDraw.Draw(sheet)
    for col, (mode, prefix) in enumerate(modes.items()):
        pixels = load(Path(str(prefix)+'-crop-frame47-eye0.afwtex'))[:, :, :3]
        sheet.paste(Image.fromarray(np.asarray(pixels)), (col*640, 30))
        draw.text((col*640+5, 8), mode, fill='white')
    sheet.save(destination/'comparison.png')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['prepare', 'analyze'])
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    globals()[args.mode](args.source, args.destination)
