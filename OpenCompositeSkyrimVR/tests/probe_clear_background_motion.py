"""Offline probe: keep native background motion when bilinear depth is coherent.

Replaces an outer, closer-depth winner only when all four input samples at the
output center agree within 1% view depth. Sky and mixed-depth footprints retain
the established resolve. This is an experiment, not a runtime fix.
"""
import argparse
import json
from pathlib import Path
import shlex
import numpy as np
from prepare_temporal_motion_probe import load
from probe_npc_motion_footprint import save


def resolve(depth, native, tight, near, far):
    h, w = depth.shape
    oh, ow = tight.shape[:2]
    Y, X = np.mgrid[:oh, :ow]
    cx = np.minimum(((2*X+1)*w)//(2*ow), w-1)
    cy = np.minimum(((2*Y+1)*h)//(2*oh), h-1)
    bx = np.floor((X+.5)*w/ow-.5).astype(int)
    by = np.floor((Y+.5)*h/oh-.5).astype(int)
    low, high = np.ones(X.shape, dtype='f4'), np.zeros(X.shape, dtype='f4')
    for dy in [0, 1]:
        for dx in [0, 1]:
            z = depth[np.clip(by+dy, 0, h-1), np.clip(bx+dx, 0, w-1)]
            low, high = np.minimum(low, z), np.maximum(high, z)
    nearest = np.ones(X.shape, dtype='f4')
    for dy in [-1, 0, 1]:
        for dx in [-1, 0, 1]:
            xx = ((2*np.clip(X+dx, 0, ow-1)+1)*w)//(2*ow)
            yy = ((2*np.clip(Y+dy, 0, oh-1)+1)*h)//(2*oh)
            nearest = np.minimum(nearest, depth[yy, xx])
    linear = lambda z: near*far/(far-np.asarray(z, dtype='f8')*(far-near))
    zlow, zhigh, znear = linear(low), linear(high), linear(nearest)
    valid = (high < 1)&(zhigh < zlow*1.01)&(znear < zlow*.99)
    result = np.where(valid[:, :, None], native[cy, cx], tight)
    return result.astype('<f2'), valid


def prepare(source, destination):
    destination.mkdir(parents=True, exist_ok=True)
    lines = (source/'native-jobs.txt').read_text().splitlines()
    jobs = [lines[0]]
    changes = []
    for index in range(0, len(lines)-1, 2):
        row = shlex.split(lines[index+1])
        frame = int(row[0])
        native = load(Path(row[18]))
        depth = load(Path(row[17]))[:, :, 0]
        tight = load(source/f'highmv/nearest1-{frame:03}.afwtex')
        result, selected = resolve(depth, native, tight, float(row[6]), float(row[7]))
        path = destination/f'motion-{frame:03}.afwtex'
        save(path, result, 34)
        changes.append(dict(frame=frame, selected=int(selected.sum()), changed=int(np.any(result != tight, -1).sum())))
        for eye in [0, 1]:
            values = shlex.split(lines[index+1+eye])
            values[12:14] = values[4:6]
            values[18] = path.resolve().as_posix()
            jobs.append(' '.join(values[:16])+' '+' '.join('"'+s+'"' for s in values[16:]))
    (destination/'jobs.txt').write_text('\n'.join(jobs)+'\n')
    (destination/'provenance.json').write_text(json.dumps(dict(description=__doc__, changes=changes), indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    prepare(args.source, args.destination)
