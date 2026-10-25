"""Depth-selected ground-NPC interior motion audit; not full skeletal validation.

Selection deliberately does not use motion magnitude. Scene-specific box and
view-depth range were visually reviewed. Photometric costs remain sensitive to
lighting, animation, sampling and occlusion; they are not ground-truth flow.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from probe_causal_npc_recovery import linear, project
from analyze_npc_roi_inputs import erode, transform
from check_temporal_image_alignment import sample


def run(source, destination):
    if source.name != 'NativeROI-20261025-082530-440388937':
        raise ValueError('Review actor selection before reuse')
    destination.mkdir(parents=True, exist_ok=True)
    rows = []
    for eye in [0, 1]:
        for f in range(4, 64, 4):
            def folder(frame): return source/f'frame-{frame:03}'
            def meta(frame): return json.loads((folder(frame)/f'eye-{eye}.json').read_text())['dispatch']
            m, p = meta(f), meta(f-4)
            rw, rh = m['renderSize']
            ow, oh = m['outputSize']
            ix, iy, _, _ = m['captureRegions']['input']
            Y, X = np.mgrid[507:539, 450:495]
            depth = load(folder(f)/f'eye-{eye}-depth.afwtex')[:, :, 0]
            z = depth[Y, X]
            distance = linear(z, m)
            mask = (distance > 3900)&(distance < 4180)
            inside = erode(mask)
            xs, ys, zz = X[inside], Y[inside], z[inside]
            if xs.size == 0:
                continue
            raw = load(folder(f)/f'eye-{eye}-raw_motion.afwtex')
            ux, uy = (xs+ix+.5)/rw, (ys+iy+.5)/rh
            bx, by, _, _ = project(ux, uy, zz, m)
            residual = raw[ys, xs]*[ow, oh]-np.stack([(bx-ux)*ow, (by-uy)*oh], -1)
            magnitude = np.linalg.norm(residual, axis=-1)
            nx, ny = xs.astype(float), ys.astype(float)
            for t in range(f, f-4, -1):
                motion = load(folder(t)/f'eye-{eye}-raw_motion.afwtex')
                dx, dy = sample(motion[..., 0], nx, ny)*rw, sample(motion[..., 1], nx, ny)*rh
                nx += dx
                ny += dy
            v = np.stack([ux*2-1, 1-uy*2, zz, np.ones_like(zz)])
            oldclip = transform(m, p)@v
            cx, cy = (oldclip[0]/oldclip[3]*.5+.5)*rw-.5-ix, (.5-oldclip[1]/oldclip[3]*.5)*rh-.5-iy
            color = load(folder(f)/f'eye-{eye}-color.afwtex')[ys, xs, :3].astype('f4')
            oldcolor = load(folder(f-4)/f'eye-{eye}-color.afwtex')
            olddepth = load(folder(f-4)/f'eye-{eye}-depth.afwtex')[:, :, 0]
            # Reject trajectories that land on a substantially different surface.
            valid = np.abs(linear(sample(olddepth, nx, ny), p)-linear(zz, m)) < linear(zz, m)*.03
            def cost(x, y):
                old = np.stack([sample(oldcolor[..., c], x, y) for c in range(3)], -1)
                return float(np.minimum(np.abs(old-color), 40)[valid].mean()) if valid.any() else None
            rows.append(dict(eye=eye, frame=f, depthSelected=int(mask.sum()), interior=int(inside.sum()),
                motionResidualP10P50P90=np.percentile(magnitude, [10, 50, 90]).tolist(),
                almostCameraOnlySamples=int((magnitude < .01).sum()),
                photometricSamples=int(valid.sum()), nativeCost4Frames=cost(nx, ny), cameraCost4Frames=cost(cx, cy)))
            if f in [16, 32, 48]:
                rgb = np.asarray(load(folder(f)/f'eye-{eye}-color.afwtex')[507:539, 450:495, :3]).copy()
                marked = rgb.copy()
                marked[inside] = [255, 0, 0]
                sheet = Image.new('RGB', (720, 286), (20, 20, 20))
                draw = ImageDraw.Draw(sheet)
                for i, (label, im) in enumerate([('Input', rgb), ('Depth-selected interior', marked)]):
                    sheet.paste(Image.fromarray(im).resize((360, 256), Image.Resampling.NEAREST), (i*360, 30))
                    draw.text((i*360+5, 8), label, fill='white')
                sheet.save(destination/f'selection-frame{f}-eye{eye}.png')
    result = dict(description=__doc__, rows=rows)
    (destination/'actor-motion.json').write_text(json.dumps(result, indent=2))
    for eye in [0, 1]:
        r = [v for v in rows if v['eye'] == eye]
        n = sum(v['photometricSamples'] for v in r)
        print(eye, 'interior', sum(v['interior'] for v in r),
              'near-camera', sum(v['almostCameraOnlySamples'] for v in r),
              'native/camera cost', [sum(v[k]*v['photometricSamples'] for v in r)/n for k in ['nativeCost4Frames', 'cameraCost4Frames']])


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    a = p.parse_args()
    run(a.source, a.destination)
