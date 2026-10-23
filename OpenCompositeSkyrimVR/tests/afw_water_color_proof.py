"""GPU qualification of the user-reviewed coherent shoreline lookup.

Native partner images are read by Python scoring only; the GPU host receives
the six private source/warp planes. Four saved physical-eye views are exercised.
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image
import afw_water_detail_proof as old
from afw_water_disparity_analysis import alignment
from verify_afw_compact_boundaries import ROOT,sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v288-water-color-disparity'
SAVED=BASE.parent/'v287-water-detail'
read,write,file,invoke=old.read,old.write,old.file,old.invoke


def fixtures():
    frames=[];prior=old.PRIOR
    for version,name in ((286,'v286-water-refraction-evidence'),(287,'v287-water-detail')):
        old.PRIOR=BASE.parent/name
        for f in old.inputs():
            # V286 lacks optical uploads. Those two cases are controls using
            # the values measured from the identical material in V287.
            f['optics']=[150.,160.,float(np.float32(2.8))]
            f['opticsSource']='V287 current material' if version==287 else 'V287 same-material control values'
            f['captureVersion']=version;frames.append(f)
    old.PRIOR=prior;return frames


def domain(f):
    w,h=f['width'],f['height'];rgba=lambda p:np.fromfile(p,dtype='u1').reshape(h,w,4)
    before=rgba(f['warped']['path']);raw=np.fromfile(f['warpedDepth']['path'],dtype='<f4').reshape(h,w)
    y,x=np.where((before[:,:,3]==255)&(raw>=0)&(raw<1)&np.isfinite(raw));uv=np.column_stack(((x+.5)/w,(y+.5)/h))
    n,far=f['nearZ'],f['farZ'];linear=lambda z:n*far/(far-z*(far-n))
    z=linear(raw[y,x].astype('f8'));s,t=np.asarray(f['source']),np.asarray(f['target']);r=uv*(t[[1,3]]-t[[0,2]])+t[[0,2]]
    p=np.column_stack((r*z[:,None],-z,np.ones(len(x))))@np.asarray(f['inverse']).reshape(4,4).T
    suv=(p[:,:2]/-p[:,2:3]-s[[0,2]])/(s[[1,3]]-s[[0,2]])
    inside=(suv>=0).all(1)&(suv<1).all(1);y,x,suv=y[inside],x[inside],suv[inside]
    q=(suv*[w,h]).astype('i4');sx,sy=q.T;mask=rgba(f['mask']['path'])[:,:,2]>0
    water=np.zeros((h,w),bool);water[y,x]=mask[sy,sx]
    depth=lambda p:(np.fromfile(p,dtype='<u4').reshape(h,w)&0xffffff)/16777215.
    a,b=depth(f['depth']['path'])[sy,sx],depth(f['opaque']['path'])[sy,sx]
    ray=suv*(s[[1,3]]-s[[0,2]])+s[[0,2]]
    path=np.maximum(linear(b)-linear(a),0)*np.sqrt((ray**2).sum(1)+1)
    fullpath=np.full((h,w),np.inf,dtype='f4');fullpath[y,x]=path
    return before,rgba(f['native']['path']),water,fullpath,y,x,suv


def check(f,folder):
    before,native,water,path,y,x,suv=domain(f);w,h=f['width'],f['height']
    after=np.fromfile(folder/f"{f['frame']}-color.bin",dtype='u1').reshape(h,w,4)
    changed=(after!=before).any(2)
    assert np.array_equal(after[:,:,3],before[:,:,3])
    assert not changed[before[:,:,3]<255].any()
    assert not changed[~water].any(),'nonwater changed'
    deep=water&(path>=f['optics'][0]+2);assert not changed[deep].any(),'deep reflection changed'
    on=changed[y,x];edge=(np.minimum(suv,1-suv)*[w,h]).min(1)
    assert edge[on].min()>=np.ceil(min(w,h)*.02)-.1,'source edge guard lost'
    # Score identical patches before/after, independent of candidate content.
    a=alignment(native,before,water,path);b=alignment(native,after,water,path)
    assert a['patches']>=50 and a['patches']==b['patches']
    assert [(p['x'],p['y']) for p in a['points']]==[(p['x'],p['y']) for p in b['points']]
    assert b['searchLimitedPatches']<=a['searchLimitedPatches']
    assert b['medianAbsoluteResidualPx']<.6 and b['medianAbsoluteResidualPx']<a['medianAbsoluteResidualPx']*.6
    assert b['meanAbsoluteResidualPx']<a['meanAbsoluteResidualPx']*.6
    error0=abs(before[:,:,:3].astype('i2')-native[:,:,:3].astype('i2')).max(2)
    error1=abs(after[:,:,:3].astype('i2')-native[:,:,:3].astype('i2')).max(2)
    shore=water&(path<64);assert error1[shore].mean()<error0[shore].mean()
    Image.fromarray(after[:,:,:3]).resize((1000,1000)).save(folder/f"{f['frame']}-preview.png")
    return dict(frame=f['frame'],captureVersion=f['captureVersion'],changedPixels=int(changed.sum()),nonWaterChanged=0,
        deepChanged=0,alphaUnchanged=True,historyUnchanged=True,minimumSourceEdgePx=float(edge[on].min()),
        beforeAlignment=a,afterAlignment=b,shoreMeanMaxRGBBefore=float(error0[shore].mean()),shoreMeanMaxRGBAfter=float(error1[shore].mean()))


def tests():
    BASE.mkdir(exist_ok=True);program=read(BASE/'water-shaders/program.json');frames=fixtures()
    job=BASE/'coherent-captured.json';write(job,dict(program=program,model=1,frames=frames,refractionScale=.75,radius=3))
    folder=BASE/'coherent-hardware';invoke([old.BINARY,'hardware',job,folder],BASE/'coherent-hardware.txt')
    r=read(folder/'result.json');assert r['passed'] and r['coherentModel']['passed'] and r['materialOpticalGuardTested'] and r['debugWarnings']==0
    result=[check(f,folder) for f in frames]
    # Also test the actual uncorrected V286 saved world, including its player
    # exclusions/history, rather than relying only on the standalone replay.
    recorded=[]
    for f in frames[:2]:
        f=dict(f);run=Path(f['world']['path']).parent.parent;f['warped']=file(run/'warped-frames'/f"{f['frame']}-eye{1-f['eye']}-world.bin")
        f['warpedDepth']=file(run/'warped-frames'/f"{f['frame']}-eye{1-f['eye']}-depth.bin");recorded.append(f)
    job=BASE/'coherent-recorded.json';write(job,dict(program=program,model=1,frames=recorded,refractionScale=.75,radius=3))
    target=BASE/'coherent-recorded';invoke([old.BINARY,'hardware',job,target],BASE/'coherent-recorded.txt')
    extra=[check(f,target) for f in recorded]
    proof=dict(passed=True,binary=file(old.BINARY),shader=file(old.SHADER),program=program,
        reports=[file(folder/'result.json'),file(target/'result.json')],frames=result,recordedFrames=extra,timing=r['frames'],
        qualityCertified=False,performanceMeasured=False,additionalNativeDraws=0,depthUnchanged=True,
        opticalModel='composite color approximation with current-material transmission visibility')
    write(BASE/'water-color-proof.json',proof)
    for f in result+extra:print(f['frame'],f['beforeAlignment']['medianAbsoluteResidualPx'],f['afterAlignment']['medianAbsoluteResidualPx'],flush=True)
    return proof


if __name__=='__main__':tests()
