"""Track reviewed sky directions through the jump capture; no history editing.

Tracks scene-space sky rays, not DLSS's opaque internal history. Current sky
color and depth plus nearest foreground distance separate a retreating branch
from unsupported color residue. A single frame alone is not that proof.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample


def meta(root, frame, eye):
    return json.loads((root/f'frame-{frame:03}'/f'eye-{eye}.json').read_text())['dispatch']

POINTS = [(8, 0, 901, 684), (12, 0, 1062, 599), (32, 1, 1206, 499)]


def trace(root, dest):
    if root.name != 'NativeROI-20261025-101839-447177218':
        raise ValueError('Review sky-ray selections before changing capture')
    dest.mkdir(parents=True, exist_ok=True)
    rows = [[] for _ in POINTS]
    directions = []
    for frame, eye, x, y in POINTS:
        m = meta(root, frame, eye)
        ix, iy, _, _ = m['captureRegions']['input']
        ox, oy, _, _ = m['captureRegions']['output']
        rw, rh = m['renderSize']; ow, oh = m['outputSize']
        u, v = (np.array([x+ox+.5, y+oy+.5])/[ow, oh]+np.array(m['rasterJitterPixels'])/[rw, rh])
        inverse = np.linalg.inv(np.array(m['currentVP']).reshape(4, 4).T)
        far = inverse @ [u*2-1, 1-v*2, 1, 1]
        near = inverse @ [u*2-1, 1-v*2, 0, 1]
        # Difference of unprojected points removes view translation exactly.
        direction = far*near[3]-near*far[3]
        direction[3] = 0
        directions.append(direction)
    for f in range(64):
        for eye in [0, 1]:
            selected = [i for i, p in enumerate(POINTS) if p[1] == eye]
            if not selected:
                continue
            m = meta(root, f, eye)
            ix, iy, iw, ih = m['captureRegions']['input']
            ox, oy, sw, sh = m['captureRegions']['output']
            rw, rh = m['renderSize']; ow, oh = m['outputSize']
            folder = root/f'frame-{f:03}'
            depth = load(folder/f'eye-{eye}-depth.afwtex')[..., 0]
            color = load(folder/f'eye-{eye}-color.afwtex')[..., :3]
            output = load(folder/f'eye-{eye}-output.afwtex')[..., :3]
            raw = load(folder/f'eye-{eye}-raw_motion.afwtex')
            motion = load(folder/f'eye-{eye}-motion.afwtex')
            vp = np.array(m['currentVP']).reshape(4, 4).T
            for index in selected:
                t = vp @ directions[index]
                uv = np.array([t[0]/t[3]*.5+.5, .5-t[1]/t[3]*.5])
                ip = uv*[rw, rh]-.5-[ix, iy]
                op = (uv-np.array(m['rasterJitterPixels'])/[rw, rh])*[ow, oh]-.5-[ox, oy]
                mp = np.floor(uv*[ow, oh]).astype(int)-[ox, oy]
                x, y = np.floor(ip+.5).astype(int)
                if not (45<x<iw-45 and 45<y<ih-45 and 0<=mp[0]<sw and 0<=mp[1]<sh):
                    raise ValueError('Sky trace left available capture support')
                yy, xx = np.nonzero(depth[y-40:y+41, x-40:x+41] < 1)
                xx, yy = xx+x-40, yy+y-40
                distance = float(np.hypot(xx-ip[0], yy-ip[1]).min()*ow/rw) if xx.size else None
                minima = {}
                for radius in [1, 4, 8, 12]:
                    first = ((2*np.maximum(mp+[ox, oy]-radius, 0)+1)*[rw, rh])//(2*np.array([ow, oh]))-[ix, iy]
                    last = ((2*np.minimum(mp+[ox, oy]+radius, [ow-1, oh-1])+1)*[rw, rh])//(2*np.array([ow, oh]))-[ix, iy]
                    minima[str(radius)] = float(depth[first[1]:last[1]+1, first[0]:last[0]+1].min())
                current = [float(sample(color[..., c], *ip)) for c in range(3)]
                result = [float(sample(output[..., c], *op)) for c in range(3)]
                row = dict(frame=f, eye=eye, inputPoint=ip.tolist(), outputPoint=op.tolist(),
                    inputRGB=current, outputRGB=result, inputMean=float(np.mean(current)), outputMean=float(np.mean(result)),
                    depth=float(depth[y, x]), nearestForegroundOutputPixels=distance, depthMinByOutputRadius=minima,
                    nativeMotionOutputPixels=(raw[y, x].astype('f4')*[ow, oh]).tolist(),
                    suppliedMotionOutputPixels=(motion[mp[1], mp[0]].astype('f4')*[ow, oh]).tolist())
                rows[index].append(row)
    report = [dict(reference=POINTS[i], rows=values) for i, values in enumerate(rows)]
    (dest/'sky-traces.json').write_text(json.dumps(report, indent=2))
    for i, values in enumerate(rows):
        f, eye, _, _ = POINTS[i]
        selection = range(max(0, f-3), f+4)
        canvas = Image.new('RGB', (240*7, 350), '#202020')
        draw = ImageDraw.Draw(canvas)
        for j, frame in enumerate(selection):
            row = values[frame]; x, y = np.rint(row['outputPoint']).astype(int)
            pixels = load(root/f'frame-{frame:03}'/f'eye-{eye}-output.afwtex')[y-30:y+30, x-30:x+30, :3]
            canvas.paste(Image.fromarray(np.array(pixels)).resize((240, 240), Image.Resampling.NEAREST), (j*240, 25))
            draw.ellipse((j*240+118, 143, j*240+126, 151), outline='red')
            draw.text((j*240+5, 5), f'Frame {frame}, eye {eye}', fill='white')
            draw.text((j*240+5, 270), f"Input {row['inputMean']:.1f} / output {row['outputMean']:.1f}\nDepth {row['depth']:.6f}\n4px min depth {row['depthMinByOutputRadius']['4']:.6f}\nSDK vertical MV {row['suppliedMotionOutputPixels'][1]:.2f}", fill='white')
        canvas.save(dest/f'trace-{i}.png')
        print('Trace', i, json.dumps([values[k] for k in selection], indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    args = p.parse_args()
    trace(args.source, args.destination)
