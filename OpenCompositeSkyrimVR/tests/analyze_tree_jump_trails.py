"""Locate dark output on currently sampled sky and audit vertical branch MVs.

Scene-specific inspection, not a perceptual score. Sky darkness is a candidate
residue signal; unsampled real subpixel branches can also meet that condition.
Candidate transitions require separate temporal review before being called trails.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from scipy.ndimage import distance_transform_edt, label
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample
from probe_causal_npc_recovery import project


def meta(root, frame, eye):
    return json.loads((root/f'frame-{frame:03}'/f'eye-{eye}.json').read_text())['dispatch']


def inspect(root, dest):
    if root.name != 'NativeROI-20261025-101839-447177218':
        raise ValueError('Review sky/tree analysis bounds for a different scene')
    dest.mkdir(parents=True, exist_ok=True)
    candidates, motion_rows = [], []
    Y, X = np.mgrid[:900, :1380]
    for f in [4, 8, 12, 16, 24, 32, 48, 60]:
        for eye in [0, 1]:
            folder = root/f'frame-{f:03}'
            m, old = meta(root, f, eye), meta(root, f-1, eye)
            rw, rh = m['renderSize']; ow, oh = m['outputSize']
            ix, iy, iw, ih = m['captureRegions']['input']
            ox, oy, _, _ = m['captureRegions']['output']
            jx, jy = m['rasterJitterPixels']
            depth = load(folder/f'eye-{eye}-depth.afwtex')[..., 0]
            color = load(folder/f'eye-{eye}-color.afwtex')[..., :3]
            raw = load(folder/f'eye-{eye}-raw_motion.afwtex')
            output = load(folder/f'eye-{eye}-output.afwtex')[:900, :, :3]
            px = (X+ox+.5)*rw/ow-.5+jx-ix
            py = (Y+oy+.5)*rh/oh-.5+jy-iy
            x0, y0 = np.floor(px).astype(int), np.floor(py).astype(int)
            valid = (x0 >= 0)&(x0+1 < iw)&(y0 >= 0)&(y0+1 < ih)
            sx, sy = np.clip(x0, 0, iw-2), np.clip(y0, 0, ih-2)
            for dy in [0, 1]:
                for dx in [0, 1]:
                    valid &= depth[sy+dy, sx+dx] == 1
            aligned = np.stack([sample(color[..., c], px, py) for c in range(3)], -1)
            distance = sample(distance_transform_edt(depth == 1), px, py)*ow/rw
            dark = (aligned-output.astype('f4')).mean(-1)
            mask = valid&(distance > 5)&(dark > 12)&(X > 30)&(X < 1350)
            components, count = label(mask)
            best = []
            for k in range(1, count+1):
                yy, xx = np.nonzero(components == k)
                if len(xx) < 2:
                    continue
                peak = np.argmax(dark[yy, xx])
                best.append(dict(frame=f, eye=eye, x=int(xx[peak]), y=int(yy[peak]),
                    pixels=len(xx), dark=float(dark[yy[peak], xx[peak]]),
                    distanceOutputPixels=float(distance[yy[peak], xx[peak]])))
            best.sort(key=lambda r:r['dark'], reverse=True)
            candidates.extend(best[:8])
            if best:
                row = best[0]; x, y = row['x'], row['y']
                left, top = max(0, min(1380-120, x-60)), max(0, min(900-120, y-60))
                montage = Image.new('RGB', (960, 515), '#202020')
                draw = ImageDraw.Draw(montage)
                for col, (name, array) in enumerate([('Current input, aligned', aligned), ('DLSS output', output)]):
                    pixels = np.rint(np.clip(array[top:top+120, left:left+120], 0, 255)).astype('u1')
                    montage.paste(Image.fromarray(pixels).resize((480, 480), Image.Resampling.NEAREST), (col*480, 30))
                    draw.text((col*480+5, 8), f'{name}: eye {eye}, frame {f}', fill='white')
                    tx, ty = col*480+(x-left+.5)*4, 30+(y-top+.5)*4
                    draw.ellipse((tx-5, ty-5, tx+5, ty+5), outline='red')
                montage.save(dest/f'candidate-f{f}-eye{eye}.png')
            # Tree-only upper region: compare raw raster vectors with camera
            # reprojection and several deliberately incorrect vertical gains.
            yy, xx = np.mgrid[10:400:2, 10:790:2]
            # Exclude the very near first-person weapon, whose projection is
            # not the world-camera/depth contract audited here.
            selected = (depth[yy, xx] > .98)&(depth[yy, xx] < 1)
            yy, xx = yy[selected], xx[selected]
            z = depth[yy, xx]
            ux, uy = (xx+ix+.5)/rw, (yy+iy+.5)/rh
            bx, by, bz, forward = project(ux, uy, z, m)
            expected = np.stack([bx-ux, by-uy], -1)
            vectors = raw[yy, xx].astype('f4')
            residual = (vectors-expected)*[ow, oh]
            old_color = load(root/f'frame-{f-1:03}'/f'eye-{eye}-color.afwtex')[..., :3]
            current = color[yy, xx].mean(-1)
            prevgray = old_color.astype('f4').mean(-1)
            jd = (np.array(old['rasterJitterPixels'])-m['rasterJitterPixels'])/[rw, rh]
            costs = {}
            coordinates = {}
            common = forward.copy()
            for gain in [-1, 0, .5, 1, 2]:
                v = vectors-jd; v[:, 1] *= gain; v += jd
                px2, py2 = xx+v[:, 0]*rw, yy+v[:, 1]*rh
                common &= (px2 >= 1)&(py2 >= 1)&(px2 < iw-2)&(py2 < ih-2)
                coordinates[gain] = px2, py2
            for gain, (px2, py2) in coordinates.items():
                costs[str(gain)] = float(np.minimum(np.abs(sample(prevgray, px2, py2)-current), 40)[common].mean())
            motion_rows.append(dict(frame=f, eye=eye, samples=len(xx), commonPhotometricSamples=int(common.sum()), verticalGainCosts=costs,
                cameraDeltaOutputPixelsP50=np.median(expected*[ow, oh], axis=0).tolist(),
                nativeMinusCameraP50P95Max=np.percentile(np.linalg.norm(residual, axis=-1), [50, 95, 100]).tolist(),
                overOnePixel=int((np.linalg.norm(residual, axis=-1) > 1).sum()),
                worst=[dict(x=int(xx[i]), y=int(yy[i]), depth=float(z[i]),
                    inputRGB=color[yy[i], xx[i]].tolist(), native=(vectors[i]*[ow, oh]).tolist(),
                    camera=(expected[i]*[ow, oh]).tolist()) for i in np.argsort(np.linalg.norm(residual, axis=-1))[-4:]]))
    (dest/'candidates.json').write_text(json.dumps(candidates, indent=2))
    (dest/'motion-audit.json').write_text(json.dumps(motion_rows, indent=2))
    print(json.dumps(dict(strongest=sorted(candidates, key=lambda r:r['dark'], reverse=True)[:8],
                         motion=motion_rows), indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    a = p.parse_args()
    inspect(a.source, a.destination)
