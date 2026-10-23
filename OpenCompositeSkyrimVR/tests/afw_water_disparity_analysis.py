"""Offline stereo placement controls. Native images are scoring references only.

Unlike RGB error alone, textured shallow-water patch alignment measures whether
riverbed features still occupy the surface disparity. No candidate is deployed.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image
import afw_water_detail_proof as fixture


def sample(a,uv):
    h,w=a.shape[:2];q=uv*np.array([w,h])-.5;b=np.floor(q).astype('i4');f=q-b
    x,y=b[:,0],b[:,1];x0=np.clip(x,0,w-1);x1=np.clip(x+1,0,w-1);y0=np.clip(y,0,h-1);y1=np.clip(y+1,0,h-1)
    if a.ndim==3:f=f[:,:,None]
    return (a[y0,x0]*(1-f[:,0])+a[y0,x1]*f[:,0])*(1-f[:,1])+(a[y1,x0]*(1-f[:,0])+a[y1,x1]*f[:,0])*f[:,1]


def smooth(a,b,x):
    t=np.clip((x-a)/(b-a),0,1);return t*t*(3-2*t)


def alignment(reference,image,water,path):
    # Patch support is independent of candidate color/score, so a candidate
    # cannot improve its score by excluding difficult pixels.
    h,w=water.shape;gray=lambda a:a[:,:,:3].astype('f4')@np.array([.2126,.7152,.0722],dtype='f4')
    native=gray(reference);generated=gray(image);results=[];radius=24;search=12
    for y in range(radius+search,h-radius-search,64):
        for x in range(radius+search,w-radius-search,64):
            box=np.s_[y-radius:y+radius,x-radius:x+radius]
            if water[box].mean()<.995 or not 4<float(np.median(path[box]))<64:continue
            a=native[box];gx=np.diff(a,axis=1)
            if np.std(a)<4 or np.mean(abs(gx))<.65:continue
            a=a-a.mean();scores=[]
            for shift in range(-search,search+1):
                b=generated[y-radius:y+radius,x-radius+shift:x+radius+shift];b=b-b.mean()
                scores.append(float(np.mean((a-b)**2)))
            k=int(np.argmin(scores))
            limited=k in (0,len(scores)-1)
            d=.5*(scores[k-1]-scores[k+1])/(scores[k-1]+scores[k+1]-2*scores[k]) if not limited and scores[k-1]+scores[k+1]>2*scores[k] else 0
            # Retain search-limit results. Dropping them would make the patch
            # set depend on candidate error, hiding precisely the worst cases.
            results.append(dict(x=x,y=y,residual=float(k-search+np.clip(d,-.5,.5)),searchLimited=limited,mse=scores[k],path=float(np.median(path[box]))))
    offsets=np.array([p['residual'] for p in results])
    return dict(patches=len(results),searchLimitedPatches=sum(p['searchLimited'] for p in results),medianAbsoluteResidualPx=float(np.median(abs(offsets))) if len(offsets) else None,
        meanAbsoluteResidualPx=float(np.mean(abs(offsets))) if len(offsets) else None,points=results)


def analyze(frame,out):
    w,h=frame['width'],frame['height'];rgba=lambda p:np.fromfile(p,dtype='u1').reshape(h,w,4)
    source=rgba(frame['world']['path']);before=rgba(frame['warped']['path']);native=rgba(frame['native']['path'])
    surface=(np.fromfile(frame['depth']['path'],dtype='<u4').reshape(h,w)&0xffffff)/16777215.
    opaque=(np.fromfile(frame['opaque']['path'],dtype='<u4').reshape(h,w)&0xffffff)/16777215.
    target_depth=np.fromfile(frame['warpedDepth']['path'],dtype='<f4').reshape(h,w)
    water=rgba(frame['mask']['path'])[:,:,2]>0
    n,f=frame['nearZ'],frame['farZ'];linear=lambda z:n*f/(f-z*(f-n))
    s,t=np.array(frame['source']),np.array(frame['target']);inv=np.array(frame['inverse']).reshape(4,4);transform=np.array(frame['transform']).reshape(4,4)
    y,x=np.where((before[:,:,3]==255)&np.isfinite(target_depth)&(target_depth>=0)&(target_depth<1))
    uv=np.column_stack(((x+.5)/w,(y+.5)/h));ray=uv*(t[[1,3]]-t[[0,2]])+t[[0,2]];z=linear(target_depth[y,x])
    p=np.column_stack((ray*z[:,None],-z,np.ones(len(x))))@inv.T
    suv=(p[:,:2]/-p[:,2:3]-s[[0,2]])/(s[[1,3]]-s[[0,2]])
    at=np.clip((suv*[w,h]).astype('i4'),[0,0],[w-1,h-1]);sx,sy=at.T
    use=water[sy,sx]&(opaque[sy,sx]>surface[sy,sx])&(opaque[sy,sx]<1)&(suv*np.array([w,h])>8).all(1)&(suv*np.array([w,h])<np.array([w,h])-8).all(1)
    y,x,uv,ray,suv,sx,sy=y[use],x[use],uv[use],ray[use],suv[use],sx[use],sy[use]
    sr=suv*(s[[1,3]]-s[[0,2]])+s[[0,2]]
    path=(linear(opaque[sy,sx])-linear(surface[sy,sx]))*np.sqrt((sr**2).sum(1)+1)
    ground=suv.copy();valid=np.ones(len(x),bool)
    for i in range(3):
        q=np.clip((ground*[w,h]).astype('i4'),[0,0],[w-1,h-1]);qx,qy=q.T
        valid &= water[qy,qx]&(opaque[qy,qx]>surface[qy,qx])&(opaque[qy,qx]<1)
        gz=linear(opaque[qy,qx]);r=ground*(s[[1,3]]-s[[0,2]])+s[[0,2]]
        p=np.column_stack((r*gz[:,None],-gz,np.ones(len(x))))@transform.T
        p=np.column_stack((ray*-p[:,2:3],p[:,2],np.ones(len(x))))@inv.T
        ground=(p[:,:2]/-p[:,2:3]-s[[0,2]])/(s[[1,3]]-s[[0,2]])
        valid &= (ground*[w,h]>8).all(1)&(ground*[w,h]<np.array([w,h])-8).all(1)
    y,x,suv,ground,path=y[valid],x[valid],suv[valid],ground[valid],path[valid]
    original=sample(source[:,:,:3],suv);trans=np.clip((150-path)/160,0,1)**2.8
    modes={
        'surface':np.zeros(len(x)),
        'thin_full':1-smooth(48,128,path),
        'optical_visible':smooth(.02,.20,trans),
        'optical_mixed':trans,
        'opaque_control':np.ones(len(x)),
    }
    deployed=Path(frame['world']['path']).parent.parent/'warped-frames'/f"{frame['frame']}-eye{1-frame['eye']}-world.bin"
    if deployed.is_file():modes['deployed']=None
    target_water=np.zeros((h,w),bool);target_water[y,x]=True;target_path=np.zeros((h,w),dtype='f4');target_path[y,x]=path
    output=[]
    for name,strength in modes.items():
        if strength is None:after=rgba(deployed)
        else:
            shifted=suv+(ground-suv)*(.75*strength[:,None]);after=before.copy()
            delta=sample(source[:,:,:3],shifted)-original
            after[y,x,:3]=np.clip(np.rint(before[y,x,:3]+delta),0,255).astype('u1')
        error=np.abs(after[y,x,:3].astype('i2')-native[y,x,:3].astype('i2')).max(1)
        groups={}
        for group,m in [('thin',path<32),('shore',(path>=32)&(path<64)),('middle',(path>=64)&(path<150)),('deep',path>=150)]:
            groups[group]=dict(pixels=int(m.sum()),meanMaxRGB=float(error[m].mean()))
        disp=alignment(native,after,target_water,target_path)
        output.append(dict(mode=name,groups=groups,alignment=disp))
        Image.fromarray(after[:,:,:3]).resize((1000,1000)).save(out/f"{frame['frame']}-{name}.png")
        if name in ('thin_full','optical_visible'):after.tofile(out/f"{frame['frame']}-{name}.bin")
        print(frame['frame'],name,groups, {k:v for k,v in disp.items() if k!='points'},flush=True)
    return dict(frame=frame['frame'],sourceEye=frame['eye'],modes=output)


def main(base):
    fixture.PRIOR=Path(base).resolve();frames=fixture.inputs();out=fixture.PRIOR/'shore-disparity-controls';out.mkdir(exist_ok=True)
    report=dict(diagnosticOnly=True,nativeInputsToRendering=0,qualityCertified=False,frames=[analyze(f,out) for f in frames])
    (out/'result.json').write_text(json.dumps(report,indent=2)+'\n');return report


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('base',type=Path);main(p.parse_args().base)
