"""Compare source-only water detail transport; native target is scoring only.

This is an offline probe, not runtime acceptance. Keep same-eye history's broad
reflection appearance and examine whether current real-eye fine water detail
is a better temporal source than the animated material correspondence alone.
"""
import json
import numpy as np
from PIL import Image
from analyze_afw_remaining_error import ART, box
from probe_afw_material_correspondence import load, mapped, sample
from probe_afw_history_filters import score


def main():
    out=ART/'v321-offline-quality/frequencies';out.mkdir(parents=True,exist_ok=True)
    reports=[]
    for folder in sorted((ART/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r,p=load(folder);depth=p('warped_depth');h,w=depth.shape;cams=r['reconstruction']['camera']['cameras']
        native=p('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        current=p('native_world_atlas')[:,r['realEye']*w:(r['realEye']+1)*w,:3]
        baseline=np.memmap(ART/'v321-direct-render-benchmark/detail/recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        rects=([[1000,1230,600,150],[1631,1390,384,384]] if r['targetEye']==0 else [[100,1230,600,150],[719,1390,384,384]])
        for ri,(x,y,cw,ch) in enumerate(rects):
            yy,xx=np.mgrid[y:y+ch,x:x+cw];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1);crop=(slice(y,y+ch),slice(x,x+cw))
            cu,cz=mapped(uv,depth[crop],cams[r['targetEye']],cams[r['realEye']],p('source_depth'))
            hu,hz=mapped(uv,depth[crop],cams[r['targetEye']],r['historyCamera'],p('history_depth'))
            wet=(sample(p('source_water'),cu)[...,2]>1)&(sample(p('history_water'),hu)[...,2]>1)
            valid=(box(wet.astype(float),12)>.9999)&(baseline[crop][...,3]>0)
            valid[:16]=valid[-16:]=False;valid[:,:16]=valid[:,-16:]=False
            b=baseline[crop][...,:3].astype(float);c=sample(current,cu);n=native[crop].astype(float)
            versions={'baseline':b,'current':c}
            for rad in [1,2,4,8]:
                low=lambda a:np.stack([box(a[...,k],rad) for k in range(3)],-1)
                versions[f'detail{rad}']=np.clip(low(b)+c-low(c),0,255)
            report=dict(capture=folder.name,rect=[x,y,cw,ch],scores={k:score(a,n,valid) for k,a in versions.items()})
            reports.append(report);print(report,flush=True)
            Image.fromarray(np.concatenate([n,*versions.values()],axis=0).astype(np.uint8)).save(out/f'{folder.name}-{ri}.png')
    (out/'report.json').write_text(json.dumps(reports,indent=2)+'\n')


if __name__=='__main__':main()
