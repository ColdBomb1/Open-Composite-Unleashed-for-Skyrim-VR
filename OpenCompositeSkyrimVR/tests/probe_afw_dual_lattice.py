"""Source-only two-lattice sampling hypothesis. Native target is score-only.

Does not change runtime, inputs, or reference images. Fixed supported opaque
regions test whether current real samples can recover detail lost in history
resampling, before spending implementation time on another live variant.
"""
import json
import numpy as np
from PIL import Image
from probe_afw_material_correspondence import load, mapped, sample
from probe_afw_history_filters import score, cubic
from analyze_afw_remaining_error import ART, box

OUT=ART/'v320-offline-quality/dual-lattice'

def taps(image,uv):
    h,w=image.shape[:2];p=uv*[w,h]-.5;b=np.floor(p).astype(int);f=p-b
    linear=sample(image,uv);sharp=np.zeros_like(linear);lo=np.full_like(linear,255);hi=np.zeros_like(linear)
    for y in range(-1,3):
        for x in range(-1,3):
            q=np.clip(b+[x,y],0,[w-1,h-1]);v=image[q[...,1],q[...,0]].astype(float)
            sharp+=v*(cubic(f[...,0]-x,-.5)*cubic(f[...,1]-y,-.5))[...,None]
            if x in (0,1) and y in (0,1):lo=np.minimum(lo,v);hi=np.maximum(hi,v)
    return linear,np.clip(sharp,lo,hi),np.prod(f*f+(1-f)*(1-f),axis=-1)

def main():
    OUT.mkdir(parents=True,exist_ok=True);reports=[]
    for rec in json.loads((ART/'v318-direct-render-benchmark/offline-review/remaining-error.json').read_text())['captures']:
        folder=next((ART/'v316-direct-render-benchmark/runtime/captures').glob(f'native-fed-{rec["frame"]}-*'))
        r,plane=load(folder);z=plane('warped_depth');h,w=z.shape;cams=r['reconstruction']['camera']['cameras']
        atlas=plane('native_world_atlas');n=atlas[:,r['targetEye']*w:(r['targetEye']+1)*w,:3];real=atlas[:,r['realEye']*w:(r['realEye']+1)*w,:3]
        old=plane('history_color')[...,:3];original=plane('warped_world');player=plane('warped_player_composite')
        for label in ('Terrain','Trees and shore'):
            x,y,cw,ch=rec['regions'][label]['rect'];crop=(slice(y,y+ch),slice(x,x+cw));yy,xx=np.mgrid[y:y+ch,x:x+cw]
            uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
            hu,hz=mapped(uv,z[crop],cams[r['targetEye']],r['historyCamera'],plane('history_depth'))
            cu,cz=mapped(uv,z[crop],cams[r['targetEye']],cams[r['realEye']],plane('source_depth'))
            hl,hc,hphase=taps(old,hu);cl,cc,cphase=taps(real,cu)
            safe=np.abs(sample(plane('source_depth'),cu)-cz)<2.3841858e-7+.005*np.maximum(1-cz,0)
            safe&=(sample(plane('source_player'),cu)==0)&(sample(plane('source_water'),cu)[...,2]==0)
            safe&=(sample(plane('history_player'),hu)==0)&(sample(plane('history_water'),hu)[...,2]==0)
            safe=box(safe.astype(float),2)>.9999
            mask=(original[crop][...,3]==255)&np.all(original[crop][...,:3]==player[crop][...,:3],-1)
            # Native target never influences weights, safety, or sampled color.
            variants={'history-linear':hl,'history-cubic':hc,'real-linear':cl,'real-cubic':cc}
            for power in (1,4,16):
                weight=cphase**power/(hphase**power+cphase**power);weight=np.where(safe,weight,0)[...,None]
                variants[f'phase-linear-{power}']=hl*(1-weight)+cl*weight
                variants[f'phase-cubic-{power}']=hc*(1-weight)+cc*weight
            scores={k:score(v,n[crop].astype(float),mask) for k,v in variants.items()}
            report=dict(frame=rec['frame'],region=label,safe=float(safe.mean()),scores=scores);reports.append(report)
            print(rec['frame'],label,{k:tuple(round(s[t],3) for t in ('mae','ssim','contrast')) for k,s in scores.items()},flush=True)
            a=np.concatenate([n[crop],hl,hc,variants['phase-cubic-4'],cc],1)
            Image.fromarray(np.uint8(np.clip(a,0,255))).save(OUT/f'{rec["frame"]}-{label}.png')
    (OUT/'report.json').write_text(json.dumps(reports,indent=2)+'\n')

if __name__=='__main__':main()
