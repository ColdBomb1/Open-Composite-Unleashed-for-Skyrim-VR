"""Measure previously occluded background, separately from the NPC halo metric.

Generated rigid silhouettes with exact motion, not Skyrim or animated skeletons.
Age is frames since the last point-sampled foreground coverage. Exclude all
current mixed-coverage pixels according to the 4x4 analytic reference samples.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
import probe_npc_motion_footprint as scene
from prepare_temporal_motion_probe import load


def analyze(root, destination, candidate=None):
    destination.mkdir(parents=True, exist_ok=True)
    y, x = np.mgrid[:scene.OH, :scene.OW]
    last = np.full(x.shape, -1, dtype=int)
    last_owner = np.zeros(x.shape, dtype='u1')
    prefixes = {k: root/f'k-{k}' for k in ['native', 'dilate5']}
    prefixes.update({k: root/f'highmv/k-{k}' for k in ['nearest1', 'disk2', 'oracle1']})
    if candidate is not None:
        prefixes['candidate'] = candidate
    accum = {}
    for frame in range(scene.N):
        owner = scene.scene(x+.5, y+.5, frame)[3]
        fg = owner != 0
        last[fg] = frame
        last_owner[fg] = owner[fg]
        if frame < 24:
            continue
        excluded = fg.copy()
        for sy in range(4):
            for sx in range(4):
                excluded |= scene.scene(x+(sx+.5)/4, y+(sy+.5)/4, frame)[3] != 0
        age = frame-last
        truth = load(root/f'frame-{frame:03}/truth.afwtex')[:, :, 0].astype('f4')
        for variant, prefix in prefixes.items():
            output = load(Path(str(prefix)+f'-crop-frame{frame}-eye0.afwtex'))[:, :, 0].astype('f4')
            for figure in range(1, 4):
                for lo, hi in [(1, 2), (3, 6), (7, 12), (13, 24)]:
                    mask = (~excluded)&(last_owner == figure)&(last >= 0)&(age >= lo)&(age <= hi)
                    error = np.abs(output[mask]-truth[mask])
                    key = (variant, figure, lo, hi)
                    total, count = accum.get(key, (0., 0))
                    accum[key] = (total+float(error.sum()), count+error.size)
    rows = [dict(variant=k, figure=i, ageFrames=[lo, hi], samples=n,
                 meanAbsoluteCodeError=total/n if n else None)
            for (k, i, lo, hi), (total, n) in accum.items()]
    (destination/'npc-wake.json').write_text(json.dumps(dict(
        description=__doc__, warmupFrames=24, rows=rows), indent=2))
    for variant in prefixes:
        values = []
        for lo, hi in [(1, 2), (3, 6), (7, 12), (13, 24)]:
            matching = [v for k, v in accum.items() if k[0] == variant and k[2:] == (lo, hi)]
            n = sum(v[1] for v in matching)
            values.append(round(sum(v[0] for v in matching)/n, 3) if n else None)
        print(variant, values)
    tiles = [('Reference', root/'frame-047/truth.afwtex'),
             ('Stationary same final geometry', root/'k-static-crop-frame47-eye0.afwtex')]
    tiles += [(k, Path(str(prefix)+'-crop-frame47-eye0.afwtex')) for k, prefix in prefixes.items()]
    sheet = Image.new('RGB', (420*len(tiles), 390), (25, 25, 25))
    draw = ImageDraw.Draw(sheet)
    for col, (label, path) in enumerate(tiles):
        tile = Image.fromarray(np.asarray(load(path)[:, :, :3])).crop((110, 160, 180, 220))
        sheet.paste(tile.resize((420, 360), Image.Resampling.NEAREST), (col*420, 30))
        draw.text((col*420+5, 8), label, fill='white')
    sheet.save(destination/'npc-wake.png')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('synthetic', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--candidate-prefix', type=Path)
    args = parser.parse_args()
    analyze(args.synthetic, args.destination, args.candidate_prefix)
