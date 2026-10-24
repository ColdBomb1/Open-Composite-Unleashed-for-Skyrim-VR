"""Check camera reprojection against captured image content, independently of DLSS.

Fits an extra +/-1 render-pixel translation on textured, depth-consistent world
samples in the upper/middle image. Excludes hands/lower screen and disocclusions.
This is a photometric diagnostic, not optical ground truth or a foliage score.
"""
import argparse,json
from pathlib import Path
import numpy as np
from prepare_temporal_motion_probe import load
from validate_native_temporal_capture import validate

def sample(a,x,y):
    x=np.clip(x,0,a.shape[1]-1.001);y=np.clip(y,0,a.shape[0]-1.001)
    ix=x.astype(int);iy=y.astype(int);fx=x-ix;fy=y-iy
    return (a[iy,ix]*(1-fx)+a[iy,ix+1]*fx)*(1-fy)+(a[iy+1,ix]*(1-fx)+a[iy+1,ix+1]*fx)*fy

def run(root,output):
    validate(root);frames=json.loads((root/'sequence_manifest.json').read_text())['frames'];rows=[]
    for frame in range(1,len(frames)):
        for eye in range(2):
            folder=root/frames[frame]['folder'];old=root/frames[frame-1]['folder']
            m=json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
            p=json.loads((old/f'eye-{eye}.json').read_text())['dispatch'];w,h=m['renderSize']
            y,x=np.mgrid[int(h*.15):int(h*.61):4,int(w*.08):int(w*.92):4]
            z=load(folder/f'eye-{eye}-depth.afwtex')[y,x,0].astype('f8')
            cur=np.array(m['currentVP']).reshape(4,4).T;prev=np.array(m['previousVP']).reshape(4,4).T
            shift=np.eye(4);shift[:3,3]=np.array(m['currentOrigin'])-m['previousOrigin']
            v=np.stack([(x+.5)/w*2-1,1-(y+.5)/h*2,z,np.ones_like(z)])
            t=(prev@shift@np.linalg.inv(cur)@v.reshape(4,-1)).reshape(v.shape)
            px=(t[0]/t[3]*.5+.5)*w-.5;py=(.5-t[1]/t[3]*.5)*h-.5;pz=t[2]/t[3]
            oldz=sample(load(old/f'eye-{eye}-depth.afwtex')[:,:,0],px,py)
            def linear(d):return p['nearZ']*p['farZ']/(p['farZ']-d*(p['farZ']-p['nearZ']))
            c=np.asarray(load(folder/f'eye-{eye}-color.afwtex')[:,:,:3],dtype='f4').mean(-1)
            previous=np.asarray(load(old/f'eye-{eye}-color.afwtex')[:,:,:3],dtype='f4').mean(-1)
            gradient=np.abs(c[y,x+1]-c[y,x-1])+np.abs(c[y+1,x]-c[y-1,x])
            valid=(z>.1)&(z<.99995)&(px>3)&(px<w-4)&(py>3)&(py<h-4)&(gradient>10)
            valid &= np.abs(linear(oldz)-linear(pz))<linear(pz)*.01
            px=px[valid];py=py[valid];target=c[y,x][valid]
            def cost(dx,dy):return float(np.minimum(np.abs(sample(previous,px+dx,py+dy)-target),30).mean())
            scores=[(cost(dx,dy),float(dx),float(dy)) for dy in np.arange(-1,1.01,.25) for dx in np.arange(-1,1.01,.25)]
            best=min(scores);jd=np.array(p.get('rasterJitterPixels',p['jitterPixels']))-m.get('rasterJitterPixels',m['jitterPixels'])
            rows.append(dict(frame=frame,eye=eye,samples=int(valid.sum()),rasterCameraCost=cost(0,0),
                bestCost=best[0],extraOffset=list(best[1:]),zeroMotionCost=float(np.minimum(np.abs(previous[y,x][valid]-target),30).mean()),
                missingJitterCost=cost(-jd[0],-jd[1]),doubleJitterCost=cost(jd[0],jd[1])))
    output.parent.mkdir(parents=True,exist_ok=True);output.write_text(json.dumps(rows,indent=2))
    for eye in range(2):
        a=[r for r in rows if r['eye']==eye]
        print('eye',eye,'median extra offset',np.median([r['extraOffset'] for r in a],axis=0))
        for key in ['rasterCameraCost','bestCost','zeroMotionCost','missingJitterCost','doubleJitterCost']:
            print(key,float(np.mean([r[key] for r in a])))

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();run(a.source,a.output)
