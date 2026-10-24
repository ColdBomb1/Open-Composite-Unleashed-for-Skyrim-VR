"""Trace one manually selected sky ray in the 20261024 branch ROI capture.

This follows camera projection, NOT DLSS's inaccessible internal history lookup.
RGB means are code values, not linear luminance or a general quality metric.
The saved crop retains full-frame coordinates; it cannot be used for SDK replay.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load
from check_temporal_image_alignment import sample
from validate_native_temporal_capture import validate


def run(root, output):
    if root.name != 'NativeROI-20261024-152244-379024328':
        raise ValueError('Scene-specific point: review before applying to another capture')
    validation = validate(root, allow_roi=True)
    output.mkdir(parents=True, exist_ok=True)
    metadata = [json.loads((root/f'frame-{f:03}/eye-0.json').read_text())['dispatch']
                for f in range(validation['stereoFrames'])]
    ref = metadata[20]
    render, display = np.array(ref['renderSize']), np.array(ref['outputSize'])
    reference_point = np.array([304., 348.])
    uv = (reference_point + ref['captureRegions']['output'][:2] + .5)/display
    uv += np.array(ref['rasterJitterPixels'])/render
    point = np.linalg.inv(np.array(ref['currentVP']).reshape(4, 4).T) @ [2*uv[0]-1, 1-2*uv[1], 1, 1]
    rows = []
    for f, m in enumerate(metadata[:21]):
        shift = np.eye(4)
        shift[:3, 3] = np.array(ref['currentOrigin'])-m['currentOrigin']
        clip = np.array(m['currentVP']).reshape(4, 4).T @ shift @ point
        uv = np.array([clip[0]/clip[3]*.5+.5, .5-clip[1]/clip[3]*.5])
        ip = uv*render-.5-m['captureRegions']['input'][:2]
        op = (uv-np.array(m['rasterJitterPixels'])/render)*display-.5-m['captureRegions']['output'][:2]
        folder = root/f'frame-{f:03}'
        depth = load(folder/'eye-0-depth.afwtex')[:, :, 0]
        c = load(folder/'eye-0-color.afwtex')[:, :, :3].astype('f4').mean(-1)
        out = load(folder/'eye-0-output.afwtex')[:, :, :3].astype('f4').mean(-1)
        motion = load(folder/'eye-0-motion.afwtex').astype('f4')
        x, y = np.rint(ip).astype(int)
        fy, fx = np.nonzero((depth>=0)&(depth<1))
        distance = np.hypot(fx-ip[0], fy-ip[1]).min()
        minima = {str(r): float(depth[y-r:y+r+1, x-r:x+r+1].min()) for r in [2, 3, 4]}
        rows.append(dict(frame=f, inputPoint=ip.tolist(), outputPoint=op.tolist(),
            inputRGBMean=float(sample(c, *ip)), outputRGBMean=float(sample(out, *op)),
            depth=float(depth[y,x]), distanceRenderPixels=float(distance),
            suppliedMotionRenderPixels=(motion[y,x]*render).tolist(), minDepthByRadius=minima))
    dt = [m['deltaTimeMs'] for m in metadata]
    report = dict(validation=validation, dtMinMedianMax=np.percentile(dt,[0,50,100]).tolist(),
                  resetFrames=[f for f,m in enumerate(metadata) if m['reset']],
                  referenceFrame=20, referenceOutputROILocalPoint=reference_point.tolist(),
                  trace=rows, limitations=__doc__)
    (output/'branch-sky-transition.json').write_text(json.dumps(report,indent=2))
    canvas = Image.new('RGB',(960,560),(30,30,30))
    draw = ImageDraw.Draw(canvas)
    for i,f in enumerate([18,19,20]):
        a = np.asarray(load(root/f'frame-{f:03}/eye-0-output.afwtex')[:,:,:3])
        im = Image.fromarray(a).crop((264,308,344,388)).resize((320,320),Image.Resampling.NEAREST)
        canvas.paste(im,(320*i,30))
        row=rows[f]
        q=(np.array(row['outputPoint'])-[264,308])*4
        xx, yy = 320*i+q[0], 30+q[1]
        draw.ellipse((xx-4,yy-4,xx+4,yy+4),outline='red',width=1)
        draw.text((320*i+8,8),f'Frame {f}: SDK output',fill='white')
        draw.text((320*i+8,365),f"Input mean: {row['inputRGBMean']:.2f}\nOutput mean: {row['outputRGBMean']:.2f}\nDepth: {row['depth']:.7f}\nNearest foreground: {row['distanceRenderPixels']:.2f} render px",fill='white')
    draw.text((8,470),'Same projected background ray (red marker); magnified 4x, no smoothing.\nCode-value means, not linear luminance. Camera trace is not DLSS internal history.\nFrame 19/20 show dark output on currently exposed sky; intervention still needs live testing.',fill='white')
    canvas.save(output/'branch-sky-transition.png')
    print(json.dumps(dict(timing=report['dtMinMedianMax'],transition=rows[18:]),indent=2))


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path)
    p.add_argument('output',type=Path)
    a=p.parse_args()
    run(a.source,a.output)
