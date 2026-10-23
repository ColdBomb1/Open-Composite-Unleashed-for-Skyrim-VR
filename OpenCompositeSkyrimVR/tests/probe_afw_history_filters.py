"""Bounded, source-only history sampling experiments on retained native pairs.

Native target is scoring only. This CPU probe proposes filters; GPU replay must
confirm a candidate before any live build uses it. No capture inputs modified.
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from analyze_afw_remaining_error import ART, box, LUMA

OUT = ART / 'v319-direct-render-benchmark/filter-probe'


def matrix(c):
    return np.array(c['vp'], np.float64).reshape(4, 4).T


def between(a, b):
    t = np.eye(4)
    t[:3, 3] = np.array(a['origin']) - b['origin']
    return matrix(b) @ t @ np.linalg.inv(matrix(a))


def project(uv, z, m):
    p = np.concatenate([uv * [2, -2] + [-1, 1], z[..., None], np.ones((*z.shape, 1))], -1) @ m.T
    return p[..., :2] / p[..., 3:] * [.5, -.5] + .5, p[..., 2] / p[..., 3]


def cubic(t, a):
    t = np.abs(t)
    return np.where(t <= 1, (a + 2) * t**3 - (a + 3) * t**2 + 1,
                    np.where(t < 2, a * t**3 - 5*a*t**2 + 8*a*t - 4*a, 0))


def score(c, n, mask):
    a, b = c @ LUMA, n @ LUMA
    ma, mb = box(a, 4), box(b, 4)
    va = np.maximum(0, box(a*a, 4) - ma*ma)
    vb = np.maximum(0, box(b*b, 4) - mb*mb)
    cov = box(a*b, 4) - ma*mb
    ssim = ((2*ma*mb+6.5025)*(2*cov+58.5225))/((ma*ma+mb*mb+6.5025)*(va+vb+58.5225))
    m = box(mask.astype(float), 4) > .99999
    return dict(pixels=int(mask.sum()), mae=float(np.abs(c-n)[mask].mean()),
        p95=float(np.percentile(np.abs(a-b)[mask],95)),
        contrast=float(np.sqrt(np.mean((a-ma)[m]**2)/np.mean((b-mb)[m]**2))),
        ssim=float(ssim[m].mean()), meanLuma=float((a-b)[mask].mean()))


def easu(taps, f):
    # CPU evaluation of the MIT-licensed FSR1 EASU kernel already vendored in
    # OpenOVR/Compositor/fsr/ffx_fsr1.h (AMD, 2021). Exact math here, not GPU's
    # approximate reciprocals. Local source-coordinate adaptation, no upscaling.
    l={p:(v[:,:,0]*.5+v[:,:,1]+v[:,:,2]*.5)/255 for p,v in taps.items()}
    direction=np.zeros_like(f);length=np.zeros(f.shape[:2])
    for y in (0,1):
        for x in (0,1):
            w=(f[:,:,0] if x else 1-f[:,:,0])*(f[:,:,1] if y else 1-f[:,:,1])
            for axis in (0,1):
                a=(x-1,y) if axis==0 else (x,y-1);b=(x+1,y) if axis==0 else (x,y+1)
                diff=l[b]-l[a];den=np.maximum(np.abs(l[b]-l[(x,y)]),np.abs(l[(x,y)]-l[a]))
                direction[:,:,axis]+=diff*w
                length+=np.minimum(np.abs(diff)/np.maximum(den,1e-8),1)**2*w
    mag=np.sum(direction**2,-1);zero=mag<1/32768
    direction=np.where(zero[:,:,None],np.array([1.,0.]),direction/np.sqrt(np.maximum(mag,1e-20))[:,:,None])
    length=(length*.5)**2
    stretch=np.sum(direction**2,-1)/np.max(np.abs(direction),-1)
    lx=1+(stretch-1)*length;ly=1-.5*length;lob=.5+(.21-.5)*length
    color=np.zeros_like(next(iter(taps.values())));total=np.zeros_like(length)
    for (x,y),c in taps.items():
        if x in (-1,2) and y in (-1,2):continue
        ox=x-f[:,:,0];oy=y-f[:,:,1]
        vx=(ox*direction[:,:,0]+oy*direction[:,:,1])*lx
        vy=(-ox*direction[:,:,1]+oy*direction[:,:,0])*ly
        d2=np.minimum(vx*vx+vy*vy,1/lob)
        weight=(1.5625*(.4*d2-1)**2-.5625)*(lob*d2-1)**2
        color+=c*weight[:,:,None];total+=weight
    lo=np.minimum.reduce([taps[p] for p in [(0,0),(1,0),(0,1),(1,1)]])
    hi=np.maximum.reduce([taps[p] for p in [(0,0),(1,0),(0,1),(1,1)]])
    return np.clip(color/np.maximum(total,1e-6)[:,:,None],lo,hi)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    previous=json.loads((ART/'v318-direct-render-benchmark/offline-review/remaining-error.json').read_text())
    reports=[]
    for region_set in previous['captures']:
        frame=region_set['frame']
        folder=next((ART/'v316-direct-render-benchmark/runtime/captures').glob(f'native-fed-{frame}-*'))
        r=json.loads((folder/'capture.json').read_text()); fs={f['name']:f for f in r['files']}
        def plane(name):
            f=fs[name]; dtype,n={28:(np.uint8,4),41:(np.float32,1),44:(np.uint32,1),62:(np.uint8,1)}[f['format']]
            a=np.memmap(folder/f['file'], dtype, 'r', shape=(f['height'],f['width'],n))
            if f['format']==44:return (a[:,:,0]&0xffffff).astype(np.float32)/0xffffff
            return a if n>1 else a[:,:,0]
        old=plane('history_color'); od=plane('history_depth'); player=plane('history_player'); water=plane('history_water')[:,:,2]
        h,w=old.shape[:2]; size=np.array([w,h]); target=r['reconstruction']['camera']['cameras'][r['targetEye']]
        forward=between(r['historyCamera'],target); inverse=np.linalg.inv(forward)
        depth=plane('warped_depth'); original=plane('warped_world'); pc=plane('warped_player_composite')
        native=plane('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        gpu=np.memmap(ART/'v318-direct-render-benchmark/recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        for label,region in region_set['regions'].items():
            x,y,cw,ch=region['rect']; crop=(slice(y,y+ch),slice(x,x+cw)); yy,xx=np.mgrid[y:y+ch,x:x+cw]
            uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1); z=depth[crop].astype(float)
            olduv,expect=project(uv,z,inverse)
            for _ in range(2):
                q=np.clip((olduv*size).astype(int),0,size-1)
                _,raw=project(olduv,od[q[:,:,1],q[:,:,0]],forward)
                olduv,expect=project(uv,raw,inverse)
            p=olduv*size-.5; base=np.floor(p).astype(int); f=p-base
            taps={}; valid=np.ones((ch,cw),bool)
            for j in range(-1,3):
                for i in range(-1,3):
                    q=np.clip(base+[i,j],0,size-1); taps[(i,j)]=old[q[:,:,1],q[:,:,0],:3].astype(float)
                    valid &= (player[q[:,:,1],q[:,:,0]]==0)&(np.abs(od[q[:,:,1],q[:,:,0]]-expect)<2.3841858e-7+.01*np.maximum(1-expect,0))
            def sample(kind,a=-.5):
                v=np.zeros((ch,cw,3))
                for (i,j),t in taps.items():
                    if kind=='linear' or kind=='smooth':
                        if i not in (0,1) or j not in (0,1):continue
                        g=f if kind=='linear' else f*f*(3-2*f)
                        wt=(g[:,:,0] if i else 1-g[:,:,0])*(g[:,:,1] if j else 1-g[:,:,1])
                    else:wt=cubic(f[:,:,0]-i,a)*cubic(f[:,:,1]-j,a)
                    v+=wt[:,:,None]*t
                return v
            linear=sample('linear'); low=np.minimum.reduce([taps[(i,j)] for i in (0,1) for j in (0,1)])
            high=np.maximum.reduce([taps[(i,j)] for i in (0,1) for j in (0,1)])
            variants={'v318_gpu':gpu[crop][:,:,:3].astype(float),'linear':linear,'smooth_fraction':sample('smooth')}
            variants['edge_adaptive']=np.where(valid[:,:,None],easu(taps,f),linear)
            dominant=(f[:,:,0]*(1-f[:,:,0])>=f[:,:,1]*(1-f[:,:,1]))
            for smooth_other in (False,True):
                cc=np.zeros_like(linear);g=f*f*(3-2*f) if smooth_other else f
                for (i,j),t in taps.items():
                    wx=cubic(f[:,:,0]-i,-.5)*(g[:,:,1] if j==1 else 1-g[:,:,1]) if j in (0,1) else 0
                    wy=cubic(f[:,:,1]-j,-.5)*(g[:,:,0] if i==1 else 1-g[:,:,0]) if i in (0,1) else 0
                    cc+=np.where(dominant,wx,wy)[:,:,None]*t
                variants['axis-cubic'+('-smooth' if smooth_other else '')]=np.where(valid[:,:,None],np.clip(cc,low,high),linear)
            for gamma in (1.5,2.2):
                cc=np.zeros_like(linear)
                for j in (0,1):
                    for i in (0,1):
                        wt=(f[:,:,0] if i else 1-f[:,:,0])*(f[:,:,1] if j else 1-f[:,:,1])
                        cc+=(taps[(i,j)]/255)**gamma*wt[:,:,None]
                variants[f'linear-gamma{gamma}']=np.power(cc,1/gamma)*255
            q=np.clip(np.rint(p).astype(int),0,size-1); variants['point']=old[q[:,:,1],q[:,:,0],:3].astype(float)
            for a in (-.25,-.5,-.75,-1):
                c=sample('cubic',a)
                for clamp in (False,True):
                    v=np.clip(c,low,high) if clamp else np.clip(c,0,255)
                    variants[f'cubic{a}'+('-clamp' if clamp else '')]=np.where(valid[:,:,None],v,linear)
            for radius in (2,3):
                v=np.zeros_like(linear);weight=np.zeros((ch,cw));safe=valid.copy()
                for j in range(1-radius,radius+1):
                    for i in range(1-radius,radius+1):
                        q=np.clip(base+[i,j],0,size-1)
                        wt=np.sinc(f[:,:,0]-i)*np.sinc((f[:,:,0]-i)/radius)*np.sinc(f[:,:,1]-j)*np.sinc((f[:,:,1]-j)/radius)
                        v+=wt[:,:,None]*old[q[:,:,1],q[:,:,0],:3];weight+=wt
                        safe&=(player[q[:,:,1],q[:,:,0]]==0)&(np.abs(od[q[:,:,1],q[:,:,0]]-expect)<2.3841858e-7+.01*np.maximum(1-expect,0))
                v/=weight[:,:,None]
                variants[f'lanczos{radius}']=np.where(safe[:,:,None],np.clip(v,low,high),linear)
            n=native[crop].astype(float); mask=(original[crop][:,:,3]==255)&np.all(original[crop][:,:,:3]==pc[crop][:,:,:3],-1)
            result=dict(frame=frame,region=label,rect=region['rect'],wideFootprintValidPercent=float(valid[mask].mean()*100),scores={})
            for name,v in variants.items():result['scores'][name]=score(v,n,mask)
            # Baseline CPU/GPU consistency check is separate from the reference score.
            result['linearVsGPU']=float(np.abs(linear-gpu[crop][:,:,:3])[mask].mean())
            shifts=[]
            for dy in (-.5,-.25,0,.25,.5):
                for dx in (-.5,-.25,0,.25,.5):
                    pp=p+[dx,dy];bb=np.floor(pp).astype(int);ff=pp-bb;cc=np.zeros_like(linear)
                    for j in (0,1):
                        for i in (0,1):
                            qq=np.clip(bb+[i,j],0,size-1);ww=(ff[:,:,0] if i else 1-ff[:,:,0])*(ff[:,:,1] if j else 1-ff[:,:,1])
                            cc+=old[qq[:,:,1],qq[:,:,0],:3]*ww[:,:,None]
                    shifts.append(dict(dx=dx,dy=dy,mae=float(np.abs(cc-n)[mask].mean())))
            result['registrationProbe']=sorted(shifts,key=lambda s:s['mae'])[:5]
            result['identityHistoryMAE']=float(np.abs(old[crop][:,:,:3].astype(float)-n)[mask].mean())
            result['historyDisplacementPixels']=np.median((olduv-uv)[mask]*size,axis=0).tolist()
            reports.append(result)
            dest=OUT/f'{frame}-{label.replace(" ","-")}';dest.mkdir(exist_ok=True)
            Image.fromarray(n.astype(np.uint8)).save(dest/'native.png')
            for name,v in variants.items():Image.fromarray(np.uint8(np.clip(v,0,255))).save(dest/f'{name}.png')
    (OUT/'summary.json').write_text(json.dumps(reports,indent=2,allow_nan=False)+'\n')
    for r in reports:
        print(r['frame'],r['region'],'linear/GPU',round(r['linearVsGPU'],3))
        print('shift',r['historyDisplacementPixels'],'identity',r['identityHistoryMAE'],'best',r['registrationProbe'][:2])
        for name,s in r['scores'].items(): print(name,*(round(s[k],4) for k in ('mae','contrast','ssim','p95')))


if __name__=='__main__':main()
