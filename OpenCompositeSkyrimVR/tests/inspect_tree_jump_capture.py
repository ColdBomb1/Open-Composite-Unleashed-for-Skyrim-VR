"""Inspect a native ROI jump sequence without inferring temporal quality."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from validate_native_temporal_capture import validate


def inspect(root, destination):
    validation = validate(root, allow_roi=True)
    destination.mkdir(parents=True, exist_ok=True)
    frames = sorted(root.glob('frame-*'))
    rows = []
    for f, folder in enumerate(frames):
        for eye in [0, 1]:
            m = json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            origin = np.array(m['currentOrigin'])
            delta = origin-m['previousOrigin']
            rows.append(dict(frame=f, eye=eye, dt=m['deltaTimeMs'], origin=origin.tolist(),
                             deltaOrigin=delta.tolist(), reset=m['reset']))
    left = [r for r in rows if r['eye'] == 0]
    report = dict(validation=validation, rows=rows,
        durationSeconds=sum(r['dt'] for r in left)/1000,
        dtPercentiles=np.percentile([r['dt'] for r in left], [0, 50, 95, 100]).tolist(),
        originRange=np.ptp([r['origin'] for r in left], axis=0).tolist(),
        descendingFrames=[r['frame'] for r in left if r['deltaOrigin'][2] < -.1],
        ascendingFrames=[r['frame'] for r in left if r['deltaOrigin'][2] > .1])
    (destination/'inspection.json').write_text(json.dumps(report, indent=2))
    indices = [0, 8, 16, 32, 48, len(frames)-1]
    sheet = Image.new('RGB', (330*6, 445*2), '#202020')
    draw = ImageDraw.Draw(sheet)
    for eye in [0, 1]:
        for i, f in enumerate(indices):
            pixels = load(frames[f]/f'eye-{eye}-output.afwtex')[..., :3]
            im = Image.fromarray(np.array(pixels)).resize((330, 412), Image.Resampling.LANCZOS)
            sheet.paste(im, (i*330, eye*445+28))
            draw.text((i*330+5, eye*445+5), f'eye {eye} / frame {f} / dz {rows[2*f+eye]["deltaOrigin"][2]:.2f}', fill='white')
    sheet.save(destination/'overview.png')
    print(json.dumps({k:v for k,v in report.items() if k not in ['rows', 'validation']}, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    a = p.parse_args()
    inspect(a.source, a.destination)
