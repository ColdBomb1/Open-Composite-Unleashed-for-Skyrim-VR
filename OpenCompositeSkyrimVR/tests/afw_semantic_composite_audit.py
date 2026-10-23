"""Evaluate recorded/replayed AFW stages. Native target is scoring-only.

python afw_semantic_composite_audit.py capture-sequence replay-root
Writes diagnostic previews/reports beside replay results, never into captures.
"""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from afw_quality_metrics import load


def dilate_square(mask):
    """24-pixel scoring band, zero extension, without wrapping image edges."""
    result = mask.copy()
    for axis in (0, 1):
        for delta in (1, 2, 4, 8, 9):
            previous = result.copy()
            lo, hi = [slice(None)]*2, [slice(None)]*2
            lo[axis], hi[axis] = slice(None, -delta), slice(delta, None)
            result[tuple(lo)] |= previous[tuple(hi)]
            result[tuple(hi)] |= previous[tuple(lo)]
    return result


def rgb(path):
    return load(path)[..., :3]


def mask_info(mask):
    ys, xs = np.nonzero(mask)
    return dict(pixels=len(xs), fraction=float(mask.mean()),
                bounds=[int(xs.min()), int(ys.min()), int(xs.max()+1), int(ys.max()+1)] if len(xs) else None)


def overlay(color, mask):
    out = color.copy()
    out[mask] = color[mask] * .45 + np.array([0, 255, 150]) * .55
    return out


def sheet(path, panels, crop=None, side=640):
    images = []
    for label, pixels in panels:
        im = Image.fromarray(pixels)
        if crop:
            im = im.crop(crop)
        im.thumbnail((side, side), Image.Resampling.LANCZOS)
        images.append((label, im))
    cell_h = max(im.height for _, im in images) + 28
    out = Image.new('RGB', (side*3, cell_h*((len(images)+2)//3)), (25, 25, 25))
    draw = ImageDraw.Draw(out)
    for i, (label, im) in enumerate(images):
        x, y = i % 3 * side, i // 3 * cell_h
        draw.text((x+8, y+7), label, fill='white')
        out.paste(im, (x, y+28))
    out.save(path)


def audit(capture, root):
    reports = []
    seq = json.loads((capture/'sequence_manifest.json').read_text())
    for item in seq['frames']:
        name = item['folder']; folder = capture/name; output = root/name
        output.mkdir(parents=True, exist_ok=True)
        report = dict(frame=name, eye=item['outputEye'], phase=item['phase'], masks={})
        for prefix in ('source', 'native_target', 'current_other_eye'):
            mask = load(folder/f'{prefix}_first_person_mask.afwtex')[..., 0] != 0
            color = rgb(folder/f'{prefix}_color.afwtex')
            report['masks'][prefix] = mask_info(mask)
            Image.fromarray(color).save(output/f'{prefix}.png')
            Image.fromarray(overlay(color, mask)).save(output/f'{prefix}_mask.png')
        native = rgb(folder/'native_target_color.afwtex')
        gt = load(folder/'native_target_first_person_mask.afwtex')[..., 0] != 0
        band = dilate_square(gt) & ~gt
        native_f = native.astype(np.float32)
        panels = [('Native reference', native)]
        for variant in ('base', 'world', 'baseline', 'repair', 'validate_player', 'combined', 'unknown_only', 'coherent', 'body_only', 'backward'):
            vdir = output/variant
            if not (vdir/'color.afwtex').exists():
                continue
            color = rgb(vdir/'color.afwtex')
            owner = load(vdir/'ownership.afwtex')[..., 0]
            err = np.abs(color.astype(np.float32)-native_f).mean(axis=2)
            body = (owner & 8) != 0
            report[variant] = dict(mae=float(err.mean()), hand_mae=float(err[gt].mean()) if gt.any() else None,
                hand_band_mae=float(err[band].mean()) if band.any() else None,
                body_pixels=int(body.sum()), body_extra=int((body & ~gt).sum()),
                body_missing=int((gt & ~body).sum()))
            panels.append((variant, color))
            Image.fromarray(color).save(vdir/'color.png')
        panels.append(('Native semantic mask (green)', overlay(native, gt)))
        sheet(output/'stages.png', panels)
        # Use native coverage only to define comparison ROIs, not synthesis.
        h, w = gt.shape
        for side, lo, hi in [('left', 0, w//2), ('right', w//2, w)]:
            ys, xs = np.nonzero(gt[:, lo:hi])
            if len(xs):
                box = (max(0, int(xs.min())+lo-100), max(0, int(ys.min())-100),
                       min(w, int(xs.max())+lo+101), min(h, int(ys.max())+101))
                sheet(output/f'{side}-stages.png', panels, box)
                comparison = [(label, pixels) for label, pixels in panels
                              if label in ('Native reference', 'baseline', 'validate_player')]
                if len(comparison) == 3:
                    comparison[-1] = ('Offline test - NOT deployed', comparison[-1][1])
                    sheet(output/f'{side}-history-comparison.png', comparison, box)
        reports.append(report)
    (root/'semantic-audit.json').write_text(json.dumps(reports, indent=2))
    print(json.dumps(reports, indent=2))


if __name__ == '__main__':
    audit(*map(Path, sys.argv[1:3]))
