"""Extend a previously prepared tight-motion replay only into nearby sky.

Requires modern full captures with explicit raster jitter. Reuses exact existing
tight motion; reconstructs native motion only for the added samples. No padding,
color/depth edits, output filtering, or changes to installed game files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shlex

import numpy as np
from prepare_temporal_motion_probe import load, camera_motion
from probe_npc_motion_footprint import save
from probe_thin_sky_motion import sky_extend_sparse


def prepare(source, destination, radius):
    destination.mkdir(parents=True, exist_ok=True)
    lines = source.read_text().splitlines()
    assert lines[0] == 'OCU_NATIVE_REPLAY 2 1'
    jobs = [lines[0]]
    previous = [None, None]
    changes = []
    for line in lines[1:]:
        row = shlex.split(line)
        assert len(row) == 21
        frame, eye, w, h, ow, oh = map(int, row[:6])
        assert list(map(float, row[12:14])) == [ow, oh] and int(row[15]) == 0
        metadata = json.loads(Path(row[16]).with_name(f'eye-{eye}.json').read_text())['dispatch']
        assert not metadata.get('legacyDlssInputs') and 'rasterJitterPixels' in metadata
        depth = load(Path(row[17]))[:, :, 0]
        tight = load(Path(row[18]))
        raw = load(Path(row[19]))
        assert depth.shape == (h, w) and raw.shape == (h, w, 2) and tight.shape == (oh, ow, 2)
        if frame:
            assert previous[eye] is not None
            delta = (np.array(previous[eye]['rasterJitterPixels'], dtype='f4')-
                     np.array(metadata['rasterJitterPixels'], dtype='f4'))/np.array([w, h], dtype='f4')
            native = (raw.astype('f4')-delta).astype('<f2')
            bad = ~np.isfinite(raw).all(-1)
            if bad.any():
                native[bad] = camera_motion(metadata, previous[eye], depth)[bad]
            ix = np.minimum(((2*np.arange(ow)+1)*w)//(2*ow), w-1)
            iy = np.minimum(((2*np.arange(oh)+1)*h)//(2*oh), h-1)
            highz = depth[iy[:, None], ix[None, :]]
            highmv = native[iy[:, None], ix[None, :]]
            result = sky_extend_sparse(highz, highmv, radius, tight)
            changed = np.any(result != tight, axis=-1)
            assert not np.any(changed & (highz < 1))
            count = int(changed.sum())
        else:
            # Prior jitter unavailable; preserve first-frame baseline exactly.
            result = np.asarray(tight)
            count = 0
        previous[eye] = metadata
        path = destination/f'frame-{frame:03}-eye-{eye}.afwtex'
        save(path, result, 34)
        row[18] = path.resolve().as_posix()
        jobs.append(' '.join(row[:16])+' '+' '.join('"'+p+'"' for p in row[16:]))
        changes.append(dict(frame=frame, eye=eye, changedMotionPixels=count))
        print(f'Prepared frame {frame} eye {eye}: {count} sky pixels', flush=True)
    (destination/'jobs.txt').write_text('\n'.join(jobs)+'\n')
    (destination/'provenance.json').write_text(json.dumps(dict(description=__doc__,
        source=str(source.resolve()), sourceSha256=hashlib.sha256(source.read_bytes()).hexdigest(),
        radiusOutputPixels=radius, changes=changes,
        initialHistory='Fresh SDK history, not original opaque state', qualityGroundTruth=False), indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--radius', type=int, choices=[2, 3, 4], default=4)
    args = parser.parse_args()
    prepare(args.source, args.destination, args.radius)
