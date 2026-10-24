"""Read-only checks for the snow-tree capture Native-20261024-130739-370918671.

ROIs are manually chosen for this scene's LEFT eye, not general tree detection.
Photometric/depth thresholds are diagnostic selections, not a perceptual score.
These checks cannot prove correct motion for subpixel geometry absent in a frame.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from prepare_temporal_motion_probe import load, dilate5
from check_temporal_image_alignment import sample
from validate_native_temporal_capture import validate


def run(root, output):
    output.mkdir(parents=True, exist_ok=True)
    validation = validate(root)
    if root.name != 'Native-20261024-130739-370918671':
        raise ValueError('Scene-specific ROIs: review them before using another capture')
    frame_motion = []
    for f in range(validation['stereoFrames']):
        m = json.loads((root/f'frame-{f:03}/eye-0.json').read_text())['dispatch']
        frame_motion.append(dict(frame=f, deltaOrigin=(np.array(m['currentOrigin'])-m['previousOrigin']).tolist(),
                                 dt=m['deltaTimeMs'], reset=m['reset'], menu=m['menuOpen']))
    rows = []
    for f in [1,7,14,21]:
        folder, old = root/f'frame-{f:03}', root/f'frame-{f-1:03}'
        m = json.loads((folder/'eye-0.json').read_text())['dispatch']
        p = json.loads((old/'eye-0.json').read_text())['dispatch']
        w, h = m['renderSize']
        x0 = 600 if f < 10 else 480
        x1, y0, y1 = x0+480, 300, 1000
        z = load(folder/'eye-0-depth.afwtex')[:, :, 0]
        raw = load(folder/'eye-0-raw_motion.afwtex').astype('f4')
        got = load(folder/'eye-0-motion.afwtex')[y0:y1,x0:x1].astype('f8')
        c = load(folder/'eye-0-color.afwtex')[:, :, :3].astype('f4').mean(-1)
        oldc = load(old/'eye-0-color.afwtex')[:, :, :3].astype('f4').mean(-1)
        oldz = load(old/'eye-0-depth.afwtex')[:, :, 0]
        jd = (np.array(p['rasterJitterPixels'])-m['rasterJitterPixels'])/[w,h]
        zz = z[y0:y1,x0:x1]
        rr = raw[y0:y1,x0:x1].astype('f8')
        native = (rr-jd).astype('<f2')
        if not np.isfinite(native).all():
            raise ValueError('This ROI has nonfinite native motion; review fallback before interpreting')
        y, x = np.mgrid[y0:y1,x0:x1]
        uv = np.stack([(x+.5)/w,(y+.5)/h])
        v = np.stack([uv[0]*2-1,1-uv[1]*2,zz,np.ones_like(zz)])
        shift = np.eye(4)
        shift[:3,3] = np.array(m['currentOrigin'])-m['previousOrigin']
        transform = np.array(m['previousVP']).reshape(4,4).T@shift@np.linalg.inv(np.array(m['currentVP']).reshape(4,4).T)
        t = (transform@v.reshape(4,-1)).reshape(v.shape)
        camera = np.moveaxis(np.stack([t[0]/t[3]*.5+.5,.5-t[1]/t[3]*.5])-uv,0,-1)-jd
        fg = (zz<.99999)&(zz>.98)
        residual = (native.astype('f8')-camera)*[w,h]
        reproduced = dilate5(zz,native).astype('f8')
        # Two-pixel crop border excluded: its neighborhood was truncated by ROI.
        error = ((reproduced-got)*[w,h])[2:-2,2:-2]
        yy, xx = np.mgrid[y0:y1:2,x0:x1:2]
        d = z[yy,xx]
        px, py = xx+raw[yy,xx,0]*w, yy+raw[yy,xx,1]*h
        prevd = sample(oldz,px,py)
        valid = (d<.99999)&(d>.98)&(np.abs(prevd-d)<.00015)
        valid &= (np.abs(c[yy,xx+1]-c[yy,xx-1])+np.abs(c[yy+1,xx]-c[yy-1,xx])>10)
        xx, yy, px, py = xx[valid], yy[valid], px[valid], py[valid]
        target = c[yy,xx]
        def cost(dx,dy):
            return float(np.minimum(np.abs(sample(oldc,px+dx,py+dy)-target),50).mean())
        scores = [(cost(dx,dy),float(dx),float(dy)) for dy in np.arange(-1,1.01,.25) for dx in np.arange(-1,1.01,.25)]
        cc, sky = c[y0:y1,x0:x1], zz==1
        median = np.nanmedian(np.where(sky,cc,np.nan),axis=1)
        bad = sky&(cc<median[:,None]-20)&(sky.sum(1)>=30)[:,None]
        rows.append(dict(frame=f,eye=0,renderROI=[x0,y0,x1,y1],foregroundCount=int(fg.sum()),
            zeroNativeForeground=int((np.all(rr==0,-1)&fg).sum()),
            nativeCameraResidualPixels=np.percentile(np.linalg.norm(residual[fg],axis=-1),[50,90,99,100]).tolist(),
            supplied5x5ReproductionErrorPixels=np.percentile(np.linalg.norm(error,axis=-1),[50,90,99,100]).tolist(),
            photometricSamples=len(xx),rawRasterCost=cost(0,0),bestExtraOffset=min(scores)[1:],bestCost=min(scores)[0],
            zeroMotionCost=float(np.minimum(np.abs(oldc[yy,xx]-target),50).mean()),
            skyPixels=int(sky.sum()),darkSkyDepthPixels=int(bad.sum())))
    result = dict(validation=validation, frameMotion=frame_motion, sampledLeftTreeChecks=rows,
                  limitations='Scene-specific sampled ROIs; no subpixel ground truth, unknown initial DLSS history, capture perturbs timing.')
    (output/'input-checks.json').write_text(json.dumps(result,indent=2))
    canvas = Image.new('RGB',(1600,850),(30,30,30))
    draw = ImageDraw.Draw(canvas)
    for i,f in enumerate([0,7,14,21]):
        for j,kind in enumerate(['color','output']):
            a = load(root/f'frame-{f:03}/eye-0-{kind}.afwtex')
            im = Image.fromarray(np.asarray(a[:,:,:3])).resize((400,400))
            canvas.paste(im,(i*400,j*425+25))
            draw.text((i*400+5,j*425+5),f'frame {f} {kind}',fill='white')
    canvas.save(output/'overview.png')
    print(json.dumps(rows,indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path)
    p.add_argument('output',type=Path)
    a = p.parse_args()
    run(a.source,a.output)
