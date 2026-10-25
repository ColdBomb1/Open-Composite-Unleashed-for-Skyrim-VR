"""Offline directional output-grid motion dilation; retains the tight baseline.

Extend only across a depth-separated non-sky boundary on the trailing side of
relative surface movement. Opposite direction is a diagnostic control. No
motion magnitude is altered and no color/history is postprocessed.
"""
import argparse
import json
from pathlib import Path
import shlex
import numpy as np
from prepare_temporal_motion_probe import load
from probe_npc_motion_footprint import save


def resolve(depth, native, tight, near, far, radius=2, leading=False,
            previous_depth=None, jitter_delta=None):
    h, w = depth.shape
    oh, ow = tight.shape[:2]
    Y, X = np.mgrid[:oh, :ow]
    def source(dx, dy):
        x = ((2*np.clip(X+dx, 0, ow-1)+1)*w)//(2*ow)
        y = ((2*np.clip(Y+dy, 0, oh-1)+1)*h)//(2*oh)
        return depth[y, x], native[y, x].astype('f4')
    center_depth, center = source(0, 0)
    baseline = np.ones(X.shape, dtype='f4')
    for dy in [-1, 0, 1]:
        for dx in [-1, 0, 1]:
            baseline = np.minimum(baseline, source(dx, dy)[0])
    linear = lambda z: near*far/(far-np.asarray(z, dtype='f8')*(far-near))
    result, best = tight.copy(), baseline.copy()
    for dy in range(-radius, radius+1):
        for dx in range(-radius, radius+1):
            if max(abs(dx), abs(dy)) <= 1 or dx*dx+dy*dy > radius*radius:
                continue
            z, mv = source(dx, dy)
            relative = (mv-center)*[ow, oh]
            speed = np.linalg.norm(relative, axis=-1)
            dot = relative[..., 0]*dx+relative[..., 1]*dy
            if not leading:
                dot = -dot
            selected = (baseline < .99999)&(z < best)&(linear(z) < linear(baseline)*.99)
            selected &= (speed > .05)&(dot > .5*np.hypot(dx, dy)*speed)
            result[selected] = mv[selected]
            best[selected] = z[selected]
    if previous_depth is not None:
        # Synthetic static-camera experiment only: current and previous view
        # depths share a coordinate system. Real camera motion requires a
        # transformed expected depth, not this shortcut.
        def previous_at(mv):
            px = np.clip(np.floor(((X+.5)/ow+mv[..., 0]+jitter_delta[0])*w).astype(int), 0, w-1)
            py = np.clip(np.floor(((Y+.5)/oh+mv[..., 1]+jitter_delta[1])*h).astype(int), 0, h-1)
            return linear(previous_depth[py, px])
        expected = linear(center_depth)
        hidden = previous_at(center) < expected*.98
        alternative = np.abs(previous_at(result)-expected) < expected*.01
        result = np.where((hidden&alternative)[..., None], result, tight)
    return result.astype('f2'), np.any(result != tight, -1)


def prepare(source, destination, radius, leading, history_gate=False):
    destination.mkdir(parents=True, exist_ok=True)
    lines = (source/'native-jobs.txt').read_text().splitlines()
    jobs, counts = [lines[0]], []
    previous_depth, previous_jitter = None, None
    for i in range(0, len(lines)-1, 2):
        row = shlex.split(lines[i+1])
        frame = int(row[0])
        native = load(Path(row[18]))
        depth = load(Path(row[17]))[:, :, 0]
        tight = load(source/f'highmv/nearest1-{frame:03}.afwtex')
        jitter = np.array(row[10:12], dtype=float)
        delta = (previous_jitter-jitter)/np.array(native.shape[1::-1]) if previous_jitter is not None else None
        motion, changed = resolve(depth, native, tight, float(row[6]), float(row[7]), radius, leading,
            previous_depth if history_gate else None, delta)
        if history_gate and previous_depth is None:
            motion, changed = tight.copy(), np.zeros(tight.shape[:2], dtype=bool)
        previous_depth, previous_jitter = depth, jitter
        path = destination/f'motion-{frame:03}.afwtex'
        save(path, motion, 34)
        counts.append(int(changed.sum()))
        for eye in [0, 1]:
            values = shlex.split(lines[i+1+eye])
            values[12:14] = values[4:6]
            values[18] = path.resolve().as_posix()
            jobs.append(' '.join(values[:16])+' '+' '.join('"'+s+'"' for s in values[16:]))
    (destination/'jobs.txt').write_text('\n'.join(jobs)+'\n')
    (destination/'provenance.json').write_text(json.dumps(dict(description=__doc__,
        source=str(source.resolve()), radius=radius, leading=leading, historyGate=history_gate,
        changedPixelsByFrame=counts), indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    p.add_argument('--radius', type=int, default=2, choices=[2, 3, 4])
    p.add_argument('--leading', action='store_true')
    p.add_argument('--history-gate', action='store_true')
    a = p.parse_args()
    prepare(a.source, a.destination, a.radius, a.leading, a.history_gate)
