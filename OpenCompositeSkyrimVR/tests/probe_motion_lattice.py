"""Isolate spatial registration of high-resolution motion from vector values.

Test-only alternatives; no claim that an unjittered lattice is the NGX contract.
Color, depth, motion magnitude, jitter parameters and K settings stay fixed.
"""
import argparse
import json
from pathlib import Path
import shlex
import numpy as np
import probe_npc_motion_footprint as scene
from prepare_temporal_motion_probe import load
from prepare_branch_motion_replay import dilate


def prepare(root, destination, fraction, oracle=False):
    destination.mkdir(parents=True, exist_ok=True)
    lines = (root/'native-jobs.txt').read_text().splitlines()
    jobs = [lines[0]]
    y, x = np.mgrid[:scene.OH, :scene.OW]
    for f in range(scene.N):
        row = shlex.split(lines[1+2*f])
        jx, jy = map(float, row[10:12])
        if oracle:
            _, z, speed, _ = scene.scene(x+.5-(1-fraction)*jx*scene.OW/scene.W,
                                         y+.5-(1-fraction)*jy*scene.OH/scene.H, f)
            mv = np.zeros((*x.shape, 2), dtype='f2')
            mv[..., 0] = -speed/scene.OW
        else:
            sx = np.clip(np.floor((x+.5)*scene.W/scene.OW+fraction*jx).astype(int), 0, scene.W-1)
            sy = np.clip(np.floor((y+.5)*scene.H/scene.OH+fraction*jy).astype(int), 0, scene.H-1)
            z = load(root/f'frame-{f:03}/depth.afwtex')[sy, sx, 0]
            mv = load(root/f'frame-{f:03}/native.afwtex')[sy, sx]
        motion = destination/f'motion-{f:03}.afwtex'
        scene.save(motion, dilate(z.astype('f4'), mv, 1), 34)
        for eye in [0, 1]:
            r = shlex.split(lines[1+2*f+eye])
            r[12:14] = r[4:6]
            r[18] = motion.resolve().as_posix()
            jobs.append(' '.join(r[:16])+' '+' '.join('"'+v+'"' for v in r[16:]))
    (destination/'jobs.txt').write_text('\n'.join(jobs)+'\n')
    (destination/'provenance.json').write_text(json.dumps(dict(description=__doc__,
        fraction=fraction, oracle=oracle, source=str(root.resolve())), indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    p.add_argument('--fraction', type=float, default=1)
    p.add_argument('--oracle', action='store_true')
    a = p.parse_args()
    prepare(a.source, a.destination, a.fraction, a.oracle)
