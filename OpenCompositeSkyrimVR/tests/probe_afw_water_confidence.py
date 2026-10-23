"""Offline comparison of color blending and coordinate blending for water.

Every output uses only recorded history and the existing source-derived motion
field. Current native target color is withheld until scoring.
"""
import json
import numpy as np
from PIL import Image
from analyze_afw_remaining_error import ART, box
from probe_afw_material_correspondence import load, mapped, sample
from probe_afw_dual_lattice import taps
from probe_afw_history_filters import score


def main():
    root=ART/'v322-offline-quality/confidence';root.mkdir(parents=True,exist_ok=True)
    reports=[]
    for folder in sorted((ART/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r,p=load(folder);depth=p('warped_depth');h,w=depth.shape;cams=r['reconstruction']['camera']['cameras']
        old=p('history_color')[...,:3];native=p('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        base=ART/'v321-direct-render-benchmark/footprint/recorded-appearance'/folder.name
        field=np.fromfile(base/'material-field.bin',np.float16).reshape((h+15)//16,(w+15)//16,4).astype(float)
        rects=([[1000,1230,600,150],[1631,1390,384,384]] if r['targetEye']==0 else [[100,1230,600,150],[719,1390,384,384]])
        for ri,(x,y,cw,ch) in enumerate(rects):
            yy,xx=np.mgrid[y:y+ch,x:x+cw];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1);crop=(slice(y,y+ch),slice(x,x+cw))
            hu,hz=mapped(uv,depth[crop],cams[r['targetEye']],r['historyCamera'],p('history_depth'))
            grid=hu*[w,h]/16/np.array(field.shape[1::-1]);conf=sample(field[...,2],grid)
            weighted=sample(field[...,:2]*field[...,2:3],grid);flow=weighted/np.maximum(conf[...,None],1e-8)
            wet=sample(p('history_water'),hu)[...,2]>1
            valid=box(wet.astype(float),12)>.9999;valid[:16]=valid[-16:]=False;valid[:,:16]=valid[:,-16:]=False
            valid &= np.all(p('warped_world')[crop][...,:3]==p('warped_player_composite')[crop][...,:3],-1)
            a,ac,_=taps(old,hu);b,bc,_=taps(old,hu+flow/[w,h]);d,dc,_=taps(old,hu+weighted/[w,h]);c=conf[...,None]
            versions={'color-blend':ac*(1-c)+bc*c,'coordinate-blend':dc,'full-offset':bc}
            n=native[crop].astype(float)
            record=dict(capture=folder.name,rect=[x,y,cw,ch],scores={k:score(v,n,valid) for k,v in versions.items()})
            reports.append(record);print(record,flush=True)
            Image.fromarray(np.concatenate([n,*versions.values()],axis=0).astype(np.uint8)).save(root/f'{folder.name}-{ri}.png')
    (root/'report.json').write_text(json.dumps(reports,indent=2)+'\n')


if __name__=='__main__':main()
