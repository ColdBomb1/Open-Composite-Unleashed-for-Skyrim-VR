"""Offline history-primary hypothesis against same-frame native target evidence.

The native target is score-only. No runtime admission or quality certification.
Current geometry and current backwards motion locate the preceding native eye.
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image

ROOT=Path(__file__).resolve().parent/'artifacts'
OUT=ROOT/'v318-direct-render-benchmark/offline-probe'

def mat(camera, key='vp'):
    return np.array(camera[key],np.float64).reshape(4,4).T

def between(a,b):
    shift=np.eye(4);shift[:3,3]=np.array(a['origin'])-b['origin']
    return mat(b)@shift@np.linalg.inv(mat(a))

def project(uv,z,m):
    p=np.concatenate((uv*[2,-2]+[-1,1],z[...,None],np.ones((*z.shape,1))),axis=-1)@m.T
    return p[...,:2]/p[...,3:4]*[.5,-.5]+.5,p[...,2]/p[...,3],p[...,3]>0

def probe(folder,step=3):
    r=json.loads((folder/'capture.json').read_text());fs={f['name']:f for f in r['files']}
    def plane(name):
        f=fs[name];dtype,n={28:(np.uint8,4),44:(np.uint32,1),41:(np.float32,1),34:(np.float16,2),62:(np.uint8,1)}[f['format']]
        p=np.memmap(folder/f['file'],dtype,'r',shape=(f['height'],f['width'],n))
        if f['format']==44:return (p[:,:,0]&0xffffff).astype(np.float64)/0xffffff
        return p[:,:,0] if n==1 else p
    old=plane('history_color');H,W=old.shape[:2];size=np.array([W,H]);yy,xx=np.mgrid[0:H:step,0:W:step];uv=np.stack(((xx+.5)/W,(yy+.5)/H),axis=-1)
    depth=plane('warped_depth')[::step,::step].astype(np.float64);world=plane('warped_world')[::step,::step]
    def nearest(a,u):
        p=np.clip((u*size).astype(np.int32),0,size-1);return a[p[...,1],p[...,0]]
    def sample(a,u,cubic=False):
        pixel=u*size-.5;base=np.floor(pixel).astype(np.int32);f=pixel-base
        v=np.zeros((*u.shape[:2],*a.shape[2:]),np.float64)
        def weight(t,i):
            if not cubic:return t if i else 1-t
            return { -1:-.5*t+t*t-.5*t*t*t,0:1-2.5*t*t+1.5*t*t*t,1:.5*t+2*t*t-1.5*t*t*t,2:-.5*t*t+.5*t*t*t }[i]
        for y in (range(-1,3) if cubic else range(2)):
            for x in (range(-1,3) if cubic else range(2)):
                q=np.clip(base+[x,y],0,size-1);w=weight(f[...,0],x)*weight(f[...,1],y)
                v+=a[q[...,1],q[...,0]]*(w[...,None] if a.ndim==3 else w)
        return v
    def inside(u):return np.all((u>.03)&(u<.97),axis=-1)
    cameras=r['reconstruction']['camera']['cameras'];target=cameras[r['targetEye']];real=cameras[r['realEye']];history=r['historyCamera']
    infinity=(mat(target)@np.linalg.inv(mat(target,'view')))[2,2]
    # Perspective [3,2] is 1 for admitted cameras.
    z=np.where(depth==1,infinity,depth)
    history_uv,expected,front=project(uv,z,between(target,history))
    source_uv,source_z,_=project(uv,z,between(target,real))
    source_motion=plane('source_motion').astype(np.float64);currentmv=sample(source_motion,source_uv)
    previous_real=dict(vp=real['previousVP'],origin=real['previousOrigin'])
    prior_uv,prior_z,_=project(source_uv,source_z,between(real,previous_real))
    cm=prior_uv-source_uv
    olddepth=plane('history_depth');oldplayer=plane('history_player');oldwater=plane('history_water')[:,:,2]
    currentplayer=plane('source_player');water=plane('source_water')[:,:,2]
    dry=nearest(water,source_uv)==0
    current_valid=(world[:,:,3]==255)&inside(source_uv)&(nearest(currentplayer,source_uv)==0)
    mv_errors={str(scale):np.percentile(np.linalg.norm((currentmv*[scale,1]-cm)*size,axis=-1)[current_valid&dry], [10,50,90,99]).tolist() for scale in (1,2,.5,-1)}
    results=[]
    atlas=plane('native_world_atlas');reference=atlas[:,r['targetEye']*W:(r['targetEye']+1)*W][::step,::step,:3]
    for mode in ('camera','motion','motion-cubic'):
        olduv=history_uv.copy();want=source_uv+currentmv
        oldz_expected=expected.copy()
        if mode.startswith('motion'):
            olduv,oldz_expected,front=project(want,prior_z,between(previous_real,history))
            for _ in range(2):
                observed=sample(olddepth,olduv)
                _,previous_z,_=project(olduv,observed,between(history,previous_real))
                olduv,oldz_expected,front=project(want,previous_z,between(previous_real,history))
        observed=sample(olddepth,olduv);rgb=np.clip(sample(old,olduv,cubic=mode.endswith('cubic'))[:,:,:3],0,255)
        return_uv,_,_=project(olduv,observed,between(history,target if mode=='camera' else previous_real))
        error=np.linalg.norm((return_uv-(uv if mode=='camera' else want))*size,axis=-1)
        valid=current_valid&inside(olduv)&front&(nearest(oldplayer,olduv)==0)
        valid&=(nearest(oldwater,olduv)==0)==dry
        valid&=np.abs(observed-oldz_expected)<2.3841858e-7+.005*np.maximum(1-oldz_expected,0)
        valid&=error<.75
        valid&=np.isfinite(rgb).all(axis=-1)&np.isfinite(currentmv).all(axis=-1)
        candidate=np.where(valid[:,:,None],rgb,world[:,:,:3])
        report=dict(mode=mode,accepted=int(valid.sum()),total=valid.size)
        for name,mask in [('dry',valid&dry&(depth<1)),('water',valid&~dry),('sky',valid&(depth==1)),('all',valid)]:
            if not mask.any():continue
            a=world[:,:,:3].astype(float)-reference;b=candidate-reference
            report[name]=dict(pixels=int(mask.sum()),beforeMAE=float(np.abs(a[mask]).mean()),afterMAE=float(np.abs(b[mask]).mean()),
                beforeLuma=float((a[mask]@[.2126,.7152,.0722]).mean()),afterLuma=float((b[mask]@[.2126,.7152,.0722]).mean()))
        destination=OUT/folder.name;destination.mkdir(parents=True,exist_ok=True)
        for name,a in [('candidate',candidate),('native',reference),('difference',np.minimum(np.abs(candidate-reference)*8,255)),('accepted',np.repeat(valid[:,:,None],3,axis=2)*255)]:
            Image.fromarray(np.uint8(np.clip(a,0,255))).resize((900,900)).save(destination/f'{mode}-{name}.png')
        results.append(report)
    result=dict(frame=r['frame'],realEye=r['realEye'],nativeReferenceValid=r['nativeReferenceValid'],motionResidualPixels=mv_errors,variants=results)
    (destination/'result.json').write_text(json.dumps(result,indent=2)+'\n');return result

if __name__=='__main__':
    reports=[probe(p.parent) for p in sorted((ROOT/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*/capture.json'))]
    (OUT/'summary.json').write_text(json.dumps(reports,indent=2)+'\n');print(json.dumps(reports,indent=2))
