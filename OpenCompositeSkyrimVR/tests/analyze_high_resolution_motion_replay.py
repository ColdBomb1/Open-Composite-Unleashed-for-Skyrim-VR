"""Compare existing bush replays; output differences are not quality scores."""
import argparse
import csv
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from prepare_temporal_motion_probe import load


def analyze(root, bush):
    variants = {
        'Undilated render-resolution MV': bush/'native-replay',
        'Current 5x5 render-resolution MV': root/'bush-current',
        'Candidate 3x3 output-resolution MV': root/'bush-highmv/k',
    }
    for region, box in [('bush', (1000, 50, 1500, 450)), ('tree', (0, 0, 500, 400))]:
        sheet = Image.new('RGB', (1500, 1305), (25, 25, 25))
        draw = ImageDraw.Draw(sheet)
        for row, frame in enumerate([10, 15, 21]):
            for col, (label, prefix) in enumerate(variants.items()):
                data = load(Path(str(prefix)+f'-crop-frame{frame}-eye0.afwtex'))
                # Camera strafing moves the bush across the captured crop.
                frame_box = ({10:(500,50,1000,450),15:(750,50,1250,450),21:box}[frame]
                             if region=='bush' else box)
                tile = Image.fromarray(np.asarray(data[:, :, :3])).crop(frame_box)
                sheet.paste(tile, (col*500, row*435+30))
                draw.text((col*500+6, row*435+7), f'{label}; frame {frame}', fill='white')
        sheet.save(root/f'{region}-highmv-comparison.png')

    different = []
    for frame in range(22):
        for eye in range(2):
            a = root/f'bush-current-crop-frame{frame}-eye{eye}.afwtex'
            b = bush/f'native-dilate5-replay-crop-frame{frame}-eye{eye}.afwtex'
            if a.read_bytes() != b.read_bytes():
                different.append([frame, eye])
    timings = {}
    for label, prefix in list(variants.items())[1:]:
        with Path(str(prefix)+'.csv').open() as stream:
            rows = list(csv.DictReader(stream))
        values = [float(row['gpu_queue_interval_ms']) for row in rows if int(row['frame']) >= 5]
        timings[label] = dict(medianMs=float(np.median(values)), rangeMs=[min(values), max(values)],
                             samples=len(values), featureFlags=sorted({int(row['feature_flags']) for row in rows}))
    result = dict(
        wrapperVsDirectDifferingCrops=different, comparedCrops=44,
        gpuSdkQueueIntervals=timings,
        timingLimitations='Single offline pass; excludes preprocessing/upload/readback and cannot predict in-game frame rate',
        imageLimitations='Fresh SDK history, 22 frames, earlier bush capture with its recorded jitter; no high-resolution truth; left-eye montage only',
        noLiveDeployment=True)
    (root/'bush-highmv-comparison.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))


def branches(root, previous):
    variants = [('Current 5x5 render MV', previous/'captured'),
                ('Low-resolution 3x3 control', previous/'r1'),
                ('Tight output-resolution MV', root/'branch-highmv/k')]
    sheet = Image.new('RGB', (1500, 860), (25, 25, 25))
    draw = ImageDraw.Draw(sheet)
    for row, box in enumerate([(220,1070,720,1470),(350,670,850,1070)]):
        for col, (label, prefix) in enumerate(variants):
            pixels = load(Path(str(prefix)+'-crop-frame21-eye0.afwtex'))
            sheet.paste(Image.fromarray(np.asarray(pixels[:,:,:3])).crop(box), (col*500,row*430+30))
            draw.text((col*500+6,row*430+7),label+'; frame 21',fill='white')
    sheet.save(root/'branch-highmv-comparison.png')
    differences=[]
    for frame in range(22):
        for eye in range(2):
            control=load(previous/f'captured-crop-frame{frame}-eye{eye}.afwtex')[:,:,:3].astype('f4')
            candidate=load(root/f'branch-highmv/k-crop-frame{frame}-eye{eye}.afwtex')[:,:,:3].astype('f4')
            differences.append(dict(frame=frame,eye=eye,meanAbsoluteCodeDifference=float(np.abs(control-candidate).mean())))
    (root/'branch-highmv-comparison.json').write_text(json.dumps(dict(
        differences=differences, qualityMetric=False,
        limitations='22-frame full capture, fresh SDK history, no ground truth. Crops are display-only; DLSS receives complete frames.'),indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('analysis', type=Path)
    parser.add_argument('existing_bush_analysis', type=Path)
    parser.add_argument('--branch-analysis', type=Path)
    args = parser.parse_args()
    analyze(args.analysis, args.existing_bush_analysis)
    if args.branch_analysis:
        branches(args.analysis,args.branch_analysis)
