"""Inspect the fresh-background experiment without feeding references into it.

Reports foliage scope and non-monotonic recovery separately from total temporal
change. These measurements are diagnostics, not perceptual flicker ground truth.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load


def recovery(traces, candidate):
    rows = []
    for eye in [0, 1]:
        a = np.load(traces/f'background-traces-eye{eye}.npz')
        b = np.load(candidate/f'scored-traces-eye{eye}.npz')
        age = np.arange(64)[:, None, None]-a['firstClear'][None]+1
        valid = a['candidates'][None]&a['background']&(age >= 1)&(age <= 16)
        pairs = valid[1:]&valid[:-1]
        for name, color in [('baseline', a['output']), ('candidate', b['corrected'])]:
            error = np.abs(color-a['lateReference']).mean(-1)
            # Increasing distance from the final clear reference is different
            # from desirable rapid convergence. Texture resampling can also
            # increase this value, so this is not a direct flicker measurement.
            delta = error[1:]-error[:-1]
            rows.append(dict(eye=eye, variant=name, samples=int(pairs.sum()),
                meanErrorIncrease=float(np.maximum(delta, 0)[pairs].mean()),
                meanErrorDecrease=float(np.maximum(-delta, 0)[pairs].mean()),
                fractionErrorIncreasesAboveOne=float((delta[pairs] > 1).mean()),
                meanColorChange=float(np.abs(color[1:]-color[:-1]).mean(-1)[pairs].mean())))
    (candidate/'recovery-variation.json').write_text(json.dumps(rows, indent=2))
    return rows


def foliage(candidate):
    spec = json.loads((candidate/'causal-probe.json').read_text())
    capture = Path(spec['source'])
    rx, ry, w, h = spec['region']
    if [rx, ry, w, h] != [850, 1350, 800, 800]:
        raise ValueError('The reviewed foliage-only upper region is specific to this crop')
    rows, worst = [], None
    for f, folder in enumerate(sorted(capture.glob('frame-*'))):
        for eye in [0, 1]:
            old = load(folder/f'eye-{eye}-output.afwtex')[ry:ry+h, rx:rx+w, :3]
            new = load(candidate/f'frame-{f:03}-eye-{eye}.afwtex')[..., :3]
            diff = np.abs(old.astype('i2')-new.astype('i2')).max(-1)[:500]
            y, x = np.unravel_index(diff.argmax(), diff.shape)
            rows.append(dict(frame=f, eye=eye, changed=int((diff > 0).sum()),
                meanAbsoluteChange=float(diff.mean()), maximum=int(diff.max())))
            if worst is None or diff.max() > worst[0]:
                worst = (int(diff.max()), f, eye, int(x), int(y))
    maximum, f, eye, x, y = worst
    folder = capture/f'frame-{f:03}'
    old = load(folder/f'eye-{eye}-output.afwtex')[ry:ry+h, rx:rx+w, :3]
    new = load(candidate/f'frame-{f:03}-eye-{eye}.afwtex')[..., :3]
    left, top = max(0, min(w-100, x-50)), max(0, min(400, y-50))
    crops = [old[top:top+100, left:left+100], new[top:top+100, left:left+100]]
    crops.append(np.minimum(np.abs(crops[0].astype('i2')-crops[1].astype('i2'))*4, 255).astype('u1'))
    canvas = Image.new('RGB', (1200, 430), '#222222')
    draw = ImageDraw.Draw(canvas)
    for i, (label, data) in enumerate(zip(['Original', 'Fresh background', 'Absolute difference x4'], crops)):
        canvas.paste(Image.fromarray(np.asarray(data)).resize((400, 400), Image.Resampling.NEAREST), (400*i, 30))
        draw.text((400*i+5, 8), label, fill='white')
    canvas.save(candidate/'foliage-largest-change.png')
    result = dict(description='Upper 500 rows contain branches/sky, excluding the lower walkway NPC region. Recorded output predates the deployed sky extension.',
        changedPixelFrames=sum(r['changed'] for r in rows),
        maximum=maximum, worstFrame=f, worstEye=eye, worstLocalXY=[x, y], rows=rows)
    (candidate/'foliage-scope.json').write_text(json.dumps(result, indent=2))
    return {k: v for k, v in result.items() if k != 'rows'}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('candidate', type=Path)
    p.add_argument('--traces', type=Path)
    a = p.parse_args()
    print(json.dumps(recovery(a.traces, a.candidate) if a.traces else foliage(a.candidate), indent=2))
