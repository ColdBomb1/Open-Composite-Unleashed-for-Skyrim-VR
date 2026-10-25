"""Scene-specific checks of the first live tight-output-motion NPC capture.

Photometric correspondence is diagnostic, not ground-truth optical flow. The
motion-selected interior may omit incorrect or missing actor vectors. These
partially occluded NPCs cannot validate an entire animated skeleton.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample
from analyze_npc_roi_inputs import transform, erode
from validate_native_temporal_capture import validate


def metadata(root, frame, eye):
    return json.loads((root/f'frame-{frame:03}'/f'eye-{eye}.json').read_text())['dispatch']


def project(m, old, x, y, z):
    w, h = m['renderSize']
    v = np.stack([(x+.5)/w*2-1, 1-(y+.5)/h*2, z, np.ones_like(z)])
    t = transform(m, old)@v.reshape(4, -1)
    return (((t[0]/t[3]*.5+.5)*w-.5).reshape(x.shape),
            ((.5-t[1]/t[3]*.5)*h-.5).reshape(y.shape))


def run(root, output):
    if root.name != 'Native-20261025-021049-417907578':
        raise ValueError('Review scene-specific NPC regions before reuse')
    validation = validate(root)
    output.mkdir(parents=True, exist_ok=True)
    rows = []
    for eye in [0, 1]:
        # Full-resolution input coordinates around visible upper-walkway actors.
        left = 1210 if eye == 0 else 750
        top, width, height = 885, 220, 115
        Y, X = np.mgrid[top:top+height, left:left+width]
        for frame in [4, 8, 12, 16]:
            folder = root/f'frame-{frame:03}'
            m, old = metadata(root, frame, eye), metadata(root, frame-1, eye)
            w, h = m['renderSize']
            ow, oh = m['outputSize']
            depth = load(folder/f'eye-{eye}-depth.afwtex')[:, :, 0]
            raw = load(folder/f'eye-{eye}-raw_motion.afwtex')
            cx, cy = project(m, old, X, Y, depth[Y, X])
            residual = raw[Y, X].astype('f8')*[w, h]-np.stack([cx-X, cy-Y], -1)
            magnitude = np.linalg.norm(residual, axis=-1)
            # Visualized support threshold, not an independent actor segmentation.
            mask = (magnitude > .05)&(Y > 925)
            inside = erode(mask)
            xs, ys = X[inside].astype(float), Y[inside].astype(float)
            color = load(folder/f'eye-{eye}-color.afwtex')[:, :, :3].astype('f4').mean(-1)
            target = color[Y, X][inside]
            nx, ny = xs.copy(), ys.copy()
            for previous in range(frame, frame-4, -1):
                motion = load(root/f'frame-{previous:03}'/f'eye-{eye}-raw_motion.afwtex')
                dx, dy = sample(motion[:, :, 0], nx, ny)*w, sample(motion[:, :, 1], nx, ny)*h
                nx += dx
                ny += dy
            cx4, cy4 = project(m, metadata(root, frame-4, eye), xs, ys, depth[Y, X][inside])
            oldcolor = load(root/f'frame-{frame-4:03}'/f'eye-{eye}-color.afwtex')[:, :, :3].astype('f4').mean(-1)
            def cost(x, y):
                return float(np.minimum(np.abs(sample(oldcolor, x, y)-target), 40).mean())
            scores = [(cost(nx+dx, ny+dy), float(dx), float(dy))
                      for dy in np.arange(-1, 1.01, .25) for dx in np.arange(-1, 1.01, .25)]

            # Independently reconstruct every resolved SDK vector in this region.
            x0, y0 = int(left*ow/w), int(top*oh/h)
            x1, y1 = int((left+width)*ow/w), int((top+height)*oh/h)
            OY, OX = np.mgrid[y0:y1, x0:x1]
            ix, iy = ((2*OX+1)*w)//(2*ow), ((2*OY+1)*h)//(2*oh)
            sx, sy = ix.copy(), iy.copy()
            best = np.ones(ix.shape, dtype='f4')
            for dy in range(-1, 2):
                for dx in range(-1, 2):
                    xx = ((2*np.clip(OX+dx, 0, ow-1)+1)*w)//(2*ow)
                    yy = ((2*np.clip(OY+dy, 0, oh-1)+1)*h)//(2*oh)
                    z = depth[yy, xx]
                    choose = z < best
                    best[choose], sx[choose], sy[choose] = z[choose], xx[choose], yy[choose]
            delta = (np.array(old['rasterJitterPixels'], dtype='f4')-
                     np.array(m['rasterJitterPixels'], dtype='f4'))/np.array([w, h], dtype='f4')
            reconstructed = (raw[sy, sx].astype('f4')-delta).astype('f2')
            supplied = load(folder/f'eye-{eye}-motion.afwtex')[y0:y1, x0:x1]
            error = np.linalg.norm((supplied.astype('f4')-reconstructed)*[ow, oh], axis=-1)
            rows.append(dict(eye=eye, frame=frame, selectedPixels=int(mask.sum()),
                interiorPixels=int(inside.sum()), nativeCost4frames=cost(nx, ny),
                cameraCost4frames=cost(cx4, cy4), bestExtraOffset=min(scores),
                motionReconstructionErrorP50P99Max=np.percentile(error, [50, 99, 100]).tolist(),
                rawMinusCameraP50P99Max=np.percentile(magnitude, [50, 99, 100]).tolist(),
                previousMatrixMaxDifference=float(np.abs(np.array(m['previousVP'])-old['currentVP']).max())))
            if frame == 16:
                sheet = Image.new('RGB', (width*4*3, height*4+30), (25, 25, 25))
                draw = ImageDraw.Draw(sheet)
                rgb = load(folder/f'eye-{eye}-color.afwtex')[top:top+height, left:left+width, :3]
                strength = np.clip(magnitude/.5, 0, 1)
                heat = np.stack([strength*255, np.zeros_like(strength), (1-strength)*255], -1).astype('u1')
                view = load(folder/f'eye-{eye}-output.afwtex')[y0:y1, x0:x1, :3]
                for col, (name, pixels) in enumerate([
                    ('Input (point enlarged)', rgb), ('Native minus camera; red >=0.5 input px', heat),
                    ('Live accumulated DLSS output (different sample grid)', view)]):
                    tile = Image.fromarray(np.asarray(pixels)).resize((width*4, height*4), Image.Resampling.NEAREST)
                    sheet.paste(tile, (col*width*4, 30))
                    draw.text((col*width*4+5, 8), name, fill='white')
                sheet.save(output/f'input-motion-eye{eye}.png')
    result = dict(validation=validation, description=__doc__, checks=rows,
        frameTimeMs=[metadata(root, f, 0)['deltaTimeMs'] for f in range(validation['stereoFrames'])])
    (output/'npc-inputs.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(rows, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    run(args.source, args.output)
