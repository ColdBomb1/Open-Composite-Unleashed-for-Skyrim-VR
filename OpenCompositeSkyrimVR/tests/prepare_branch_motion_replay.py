"""Prepare offline dilation-radius comparisons with captured color/detail fixed.

No live configuration changes. Captured motion is the control. Alternate motion
uses finite native total motion minus measured raster jitter, then closest-depth
selection. Frame zero retains captured motion (prior jitter unavailable); replay
starts fresh SDK history, so these are not exact reproductions of live output.
"""
import argparse
import json
from pathlib import Path
import shlex
import struct
import numpy as np
from prepare_native_temporal_replay import prepare
from prepare_temporal_motion_probe import load, camera_motion


def dilate(depth, motion, radius):
    h, w = depth.shape
    result = motion.copy()
    columns = np.arange(w)
    for start in range(0, h, 128):
        end = min(start + 128, h)
        rows = np.arange(start, end)
        best = np.ones((end-start, w), dtype='f4')
        block = result[start:end]
        for dy in range(-radius, radius+1):
            iy = np.clip(rows+dy, 0, h-1)[:, None]
            for dx in range(-radius, radius+1):
                ix = np.clip(columns+dx, 0, w-1)[None, :]
                z = depth[iy, ix]
                use = z < best
                np.copyto(best, z, where=use)
                np.copyto(block, motion[iy, ix], where=use[:, :, None])
    return result


def run(source, output, radii):
    source = source.resolve()
    output.mkdir(parents=True, exist_ok=True)
    prepare(source, output/'captured-jobs.txt')
    lines = (output/'captured-jobs.txt').read_text().splitlines()
    jobs = {r: [lines[0]] for r in radii}
    previous = [None, None]
    rows = []
    for line in lines[1:]:
        values = shlex.split(line)
        if len(values) != 21:
            raise ValueError('Unexpected replay record')
        frame, eye, w, h = map(int, values[:4])
        folder = Path(values[16]).parent
        m = json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
        if m.get('legacyDlssInputs') or 'rasterJitterPixels' not in m:
            raise ValueError('Requires modern motion and explicit raster jitter')
        depth = load(folder/f'eye-{eye}-depth.afwtex')[:, :, 0]
        raw = load(folder/f'eye-{eye}-raw_motion.afwtex')
        captured = load(folder/f'eye-{eye}-motion.afwtex')
        native = np.asarray(captured).copy()
        if frame:
            jd = (np.array(previous[eye]['rasterJitterPixels'], dtype='f4')
                  - np.array(m['rasterJitterPixels'], dtype='f4')) / np.array([w,h], dtype='f4')
            native = (np.asarray(raw, dtype='f4')-jd).astype('<f2')
            bad = ~np.isfinite(raw).all(-1)
            if bad.any():
                native[bad] = camera_motion(m, previous[eye], depth)[bad]
            # Independent reproduction of the installed 5x5 selection. Error is
            # a preprocessing check, never an image-quality or motion-truth score.
            reproduced = dilate(depth, native, 2)
            difference = np.linalg.norm((reproduced.astype('f4')-captured.astype('f4'))*[w,h], axis=-1)
            rows.append(dict(frame=frame, eye=eye, nonfiniteNative=int(bad.sum()),
                             captured5x5ErrorPixels=np.percentile(difference,[50,95,99,100]).tolist()))
        previous[eye] = m
        for radius in radii:
            # Preserve frame-zero source exactly; all modes reset SDK history.
            a = dilate(depth, native, radius) if frame else native
            path = (output/f'r{radius}-frame{frame}-eye{eye}.afwtex').resolve()
            with path.open('wb') as f:
                f.write(struct.pack('<8s7I',b'AFWTEX1\0',1,36,w,h,34,4,w*4))
                f.write(a.tobytes())
            record = values.copy()
            record[18] = path.as_posix()
            jobs[radius].append(' '.join(record[:16])+' '+' '.join('"'+p+'"' for p in record[16:]))
        print(f'Prepared frame {frame} eye {eye}', flush=True)
    for radius, records in jobs.items():
        (output/f'r{radius}-jobs.txt').write_text('\n'.join(records)+'\n')
    (output/'motion-reproduction.json').write_text(json.dumps(rows,indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--radii', type=int, nargs='+', default=[1,3])
    a = p.parse_args()
    if len(set(a.radii)) != len(a.radii) or any(r < 0 or r > 4 for r in a.radii):
        p.error('Use distinct radii in 0..4')
    run(a.source, a.output, a.radii)
