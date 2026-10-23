"""Score offline replacement depth against withheld native depth, never a runtime input."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import numpy as np

def texture(path, fmt, dtype):
    data=path.read_bytes()
    magic,version,offset,w,h,actual,bpp,pitch=struct.unpack_from('<8s7I',data)
    assert magic[:7]==b'AFWTEX1' and version==1 and actual==fmt
    assert offset>=36 and pitch==w*bpp and len(data)==offset+pitch*h
    assert np.dtype(dtype).itemsize==bpp
    return np.frombuffer(data,dtype=dtype,offset=offset).reshape(h,w)

def score(truth, candidate, world, infinity):
    assert truth.shape==candidate.shape==world.shape
    valid=world & np.isfinite(truth) & (truth>=0) & (truth<=1)
    known=valid & np.isfinite(candidate) & (candidate>=0) & (candidate<=1)
    # Raw-depth equivalent of about 1% view-depth error plus float roundoff.
    # This is an audit threshold, NOT a proof that smaller errors are safe to
    # use for occlusion, nor a quality policy to deploy.
    tolerance=2*np.finfo(np.float32).eps+.01*np.maximum(infinity-truth,0)
    near=known & (candidate < truth-tolerance)
    far=known & (candidate > truth+tolerance)
    unknown=valid & ~known
    count=int(valid.sum())
    def metric(mask):
        n=int(mask.sum());return dict(pixels=n,percent=n*100/count if count else None)
    return dict(worldPixels=count,unknown=metric(unknown),tooNear=metric(near),tooFar=metric(far),
                withinTolerance=metric(known & ~near & ~far),
                geometryMissing=metric(unknown & (truth<1)),
                falseGeometryOnSky=metric(known & (truth==1) & (candidate<1)),
                exactDepth=metric(known & (candidate==truth)))

def report(capture, replay):
    samples=[]
    for n in range(4):
        name=f'sample-{n}-eye-{n%2}';source=capture/name;result=replay/name
        truth=texture(source/'target-depth.afw',41,'<f4')
        world=texture(source/'target-mask.afw',62,'u1')==0
        current=texture(result/'current-depth.afw',42,'<u4').view('<f4')
        history=texture(result/'history-gap-depth.afw',42,'<u4').view('<f4')
        assert not np.any(np.isfinite(current)&np.isfinite(history)), 'history replaced current data'
        combined=np.where(np.isfinite(current),current,history)
        params=np.frombuffer((result/'params.bin').read_bytes(),dtype='<f4')
        assert len(params)==48
        infinity=float(params[46]);assert 1<=infinity<=1.01
        interior=world.copy();inset=26
        interior[:inset,:]=False;interior[-inset:,:]=False;interior[:,:inset]=False;interior[:,-inset:]=False
        sample=dict(name=name,worldPixels=int(world.sum()),
            current=score(truth,current,world,infinity),withHistory=score(truth,combined,world,infinity),
            currentInterior=score(truth,current,interior,infinity),withHistoryInterior=score(truth,combined,interior,infinity))
        # Missing values must fail open for visibility. A max reduction mirrors
        # the native shader's conservative intent but is NOT its captured grid.
        # Report the unresolved fraction without claiming exact object culling.
        for key,depth in [('current',current),('withHistory',combined)]:
            z=np.where(np.isfinite(depth),depth,1)
            h,w=z.shape;hh=h//4*4;ww=w//4*4
            coarse=z[:hh,:ww].reshape(hh//4,4,ww//4,4).max(axis=(1,3))
            oracle=truth[:hh,:ww].reshape(hh//4,4,ww//4,4).max(axis=(1,3))
            blocks=world[:hh,:ww].reshape(hh//4,4,ww//4,4).all(axis=(1,3))
            sample[key+'CoarseProxy']=score(oracle,coarse,blocks,infinity)
        samples.append(sample)
    inputs=[]
    for base in [capture,replay]:
        for sample in samples:
            names=['target-depth.afw','target-mask.afw'] if base==capture else ['current-depth.afw','history-gap-depth.afw','params.bin']
            for name in names:
                p=base/sample['name']/name;inputs.append(dict(path=str(p.resolve()),sha256=hashlib.sha256(p.read_bytes()).hexdigest()))
    return dict(schema=1,productionCandidate=False,deployed=False,samples=samples,inputs=inputs,
        limitations='Existing V64/V66 snapshots, not native prepass/culling snapshots. 1% error threshold does not certify occlusion safety. Coarse proxy is not actual captured visibility buffer. No object-visibility equivalence or whole-game saving is measured. History uses camera reprojection without moving-object verification; unknown depth must fail open.')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('capture',type=Path);p.add_argument('replay',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.capture,a.replay);a.output.write_text(json.dumps(r,indent=2)+'\n')
    for s in r['samples']:
        print(s['name'],json.dumps({k:{metric:round(s[k][metric]['percent'],3) for metric in ('unknown','tooNear','tooFar')} for k in ('current','withHistory','withHistoryInterior')}))
