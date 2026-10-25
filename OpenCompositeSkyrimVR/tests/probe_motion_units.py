"""Re-encode an existing high-resolution motion sequence at equivalent scales.

Offline NGX input probe only. Quantization can differ; the intended displacement
is unchanged. Run with direct-highmv-units and the printed explicit MV scales.
"""
import argparse
import json
from pathlib import Path
import shlex
import numpy as np
from prepare_temporal_motion_probe import load
from probe_npc_motion_footprint import save


def prepare(jobs_path, destination, mode):
    destination.mkdir(parents=True, exist_ok=True)
    lines = jobs_path.read_text().splitlines()
    jobs = [lines[0]]
    scales = None
    converted = {}
    for line in lines[1:]:
        row = shlex.split(line)
        width, height = map(int, row[4:6])
        if list(map(float, row[12:14])) != [width, height]:
            raise ValueError('Source must use UV motion scaled by output dimensions')
        factor = np.array([width, height] if mode == 'pixels' else [1/16, 1/16], dtype='f4')
        current_scales = (np.array([width, height])/factor).tolist()
        if scales is not None and scales != current_scales:
            raise ValueError('Changing output size is unsupported by this probe')
        scales = current_scales
        source = Path(row[18])
        if source not in converted:
            original = load(source)
            if original.shape != (height, width, 2):
                raise ValueError('Source motion must already be output resolution')
            motion = original.astype('f4')*factor
            path = destination/f'motion-{len(converted):03}.afwtex'
            save(path, motion.astype('<f2'), 34)
            converted[source] = path.resolve().as_posix()
        row[18] = converted[source]
        row[12:14] = list(map(str, scales))
        jobs.append(' '.join(row[:16])+' '+' '.join('"'+p+'"' for p in row[16:]))
    (destination/'jobs.txt').write_text('\n'.join(jobs)+'\n')
    report = dict(description=__doc__, source=str(jobs_path.resolve()), mode=mode,
                  motionScale=scales, uniqueMotionFrames=len(converted))
    (destination/'provenance.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('jobs', type=Path)
    p.add_argument('destination', type=Path)
    p.add_argument('--mode', choices=['pixels', 'uv16'], required=True)
    args = p.parse_args()
    prepare(args.jobs, args.destination, args.mode)
