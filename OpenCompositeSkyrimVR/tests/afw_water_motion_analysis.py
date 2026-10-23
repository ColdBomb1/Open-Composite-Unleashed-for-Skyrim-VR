"""Offline water motion evidence; not a replacement for image-quality review."""
import json
from pathlib import Path
import numpy as np


def layer_depth_statistics(surface, opaque, mask, near, far, baseline, focal_pixels):
    """Estimate the lateral disparity lost by placing transmitted color on water.

    Depth is D24 in the same viewport convention as the finished camera.
    This is a depth diagnostic, not a model of refraction or Fresnel blending.
    """
    if surface.shape!=opaque.shape or surface.shape!=mask.shape:
        raise ValueError('water depth extent')
    if not (np.isfinite([near,far,baseline,focal_pixels]).all() and 0<near<far and focal_pixels>0):
        raise ValueError('water depth camera')
    a=surface.astype('u4')&0xffffff;b=opaque.astype('u4')&0xffffff
    valid=mask&(a<0xffffff)&(b<0xffffff)
    if not valid.any():return dict(available=False,waterPixels=0)
    av=a[valid].astype('f8')/16777215;bv=b[valid].astype('f8')/16777215
    za=near*far/(far-av*(far-near));zb=near*far/(far-bv*(far-near))
    disparity=abs(baseline)*focal_pixels*(1/za-1/zb)
    behind=(b[valid].astype('i8')-a[valid].astype('i8'))>2
    return dict(available=True,waterPixels=int(valid.sum()),opaqueBehindSurfacePixels=int(behind.sum()),
        opaqueInFrontPixels=int((b[valid].astype('i8')+2<a[valid]).sum()),
        absoluteDisparityDifferencePercentiles=np.percentile(abs(disparity),[0,25,50,75,90,99,100]).tolist(),
        signedDisparityDifferenceMedian=float(np.median(disparity)),
        disparityDifferenceOverOnePixel=int((abs(disparity)>1).sum()),
        refractionModel=False)


def motion_statistics(camera, mask, depth, motion):
    """Reproduce the source-camera motion calculation on water-covered pixels.

    CPU/GPU rounding can differ close to the half-pixel acceptance boundary.
    Large mismatches are useful evidence; these statistics are not a pass gate.
    """
    h,w=mask.shape
    y,x=np.where(mask & ((depth & 0xffffff)<0xffffff))
    if not len(x):return dict(available=False,waterPixels=0)
    matrix=lambda a:np.asarray(a,dtype='f8').reshape(4,4).T
    shift=np.eye(4);shift[:3,3]=np.asarray(camera['origin'])-camera['previousOrigin']
    transform=(matrix(camera['previousVP'])@shift@np.linalg.inv(matrix(camera['vp']))).astype('f4')
    uv=np.column_stack(((x+.5)/w,(y+.5)/h)).astype('f4')
    raw=((depth[y,x]&0xffffff).astype('f4')/np.float32(16777215))
    clip=np.column_stack((uv[:,0]*2-1,1-uv[:,1]*2,raw,np.ones(len(x),dtype='f4'))).astype('f4')
    projected=clip@transform.T
    expected=((projected[:,:2]/projected[:,3:4])*np.array([.5,-.5],dtype='f4')+.5-uv).astype('f2').astype('f4')
    observed=motion[y,x].astype('f4');scale=np.array([w,h],dtype='f4')
    error=(observed-expected)*scale;movement=expected*scale
    finite=np.isfinite(error).all(axis=1)&(projected[:,3]>0)
    magnitude=np.linalg.norm(error[finite],axis=1)
    accepted=(error[finite]**2).sum(axis=1)<=np.maximum(.25,.0025*(movement[finite]**2).sum(axis=1))
    return dict(available=True,waterPixels=len(x),nonfinitePixels=int((~finite).sum()),
        approximateStaticAcceptedPixels=int(accepted.sum()),approximateStaticRejectedPixels=int((~accepted).sum()),
        errorOver32Pixels=int((magnitude>32).sum()),
        residualPixelPercentiles=np.percentile(magnitude,[0,25,50,75,90,99,100]).tolist() if len(magnitude) else [])


def analyze(base):
    results=[]
    for run in (Path(base)/'runtime').iterdir():
        log=run/'compact-scene.jsonl'
        if not log.is_file():continue
        rows=[json.loads(line) for line in log.open()]
        warps={r['frame']:r for r in rows if r.get('event')=='finished_frame_warp'}
        for r in rows:
            if r.get('event')!='finished_water_evidence_files':continue
            frame,eye,w,h=r['frame'],r['eye'],r['width'],r['height']
            mask=np.fromfile(run/'water-evidence'/f'{frame}-eye{eye}-coverage.bin',dtype='u1').reshape(h,w,4)[:,:,2]>0
            depth=np.fromfile(run/'finished-frames'/f'{frame}-eye{eye}-depth.bin',dtype='<u4').reshape(h,w)
            motion=np.fromfile(run/'finished-frames'/f'{frame}-eye{eye}-motion.bin',dtype='<f2').reshape(h,w,2)
            result=motion_statistics(warps[frame]['camera']['cameras'][eye],mask,depth,motion)
            original=np.fromfile(run/'submission-frames'/f'{frame}-eye{eye}-native.bin',dtype='u1').reshape(h,w,4)
            private=np.fromfile(run/'finished-frames'/f'{frame}-eye{eye}-composite.bin',dtype='u1').reshape(h,w,4)
            error=np.abs(original[:,:,:3].astype('i2')-private[:,:,:3].astype('i2')).max(axis=2)
            result.update(frame=frame,eye=eye,run=run.name,
                waterMeanMaxRGBError=float(error[mask].mean()) if mask.any() else None,
                otherMeanMaxRGBError=float(error[~mask].mean()) if (~mask).any() else None)
            opaque_path=run/'water-evidence'/f'{frame}-eye{eye}-opaque-depth.bin'
            if opaque_path.is_file():
                opaque=np.fromfile(opaque_path,dtype='<u4').reshape(h,w)
                params=warps[frame]['parameters'];fov=params['target']
                result['layerDepth']=layer_depth_statistics(depth,opaque,mask,params['nearZ'],params['farZ'],
                    params['transform'][3],w/(fov[1]-fov[0]))
            results.append(result)
    return dict(frames=results,approximateCPUReproduction=True,imageQualityCertified=False)


if __name__=='__main__':
    import sys
    print(json.dumps(analyze(Path(sys.argv[1])),indent=2))
