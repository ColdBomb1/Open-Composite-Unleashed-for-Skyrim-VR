"""Check sharper history sampling at the corrected water appearance position.

Recorded sources and estimated material flow only. Native target scores outputs
but never supplies coordinates, confidence or color.
"""
import json
import numpy as np
from analyze_afw_remaining_error import ART
from probe_afw_material_correspondence import load,mapped,sample
from probe_afw_dual_lattice import taps
from probe_afw_history_filters import score

def main():
    out=ART/'v320-offline-quality/water-detail-probe.json';reports=[]
    for rec in json.loads((ART/'v318-direct-render-benchmark/offline-review/remaining-error.json').read_text())['captures']:
        folder=next((ART/'v316-direct-render-benchmark/runtime/captures').glob(f'native-fed-{rec["frame"]}-*'))
        r,plane=load(folder);z=plane('warped_depth');h,w=z.shape;cams=r['reconstruction']['camera']['cameras']
        native=plane('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3];old=plane('history_color')[...,:3]
        root=ART/'v320-direct-render-benchmark/detail/recorded-appearance'/folder.name
        field=np.fromfile(root/'material-field.bin',np.float16).reshape((h+15)//16,(w+15)//16,4).astype(float)
        original=plane('warped_world');player=plane('warped_player_composite')
        for rect in (rec['regions']['Water']['rect'],[2048,1536,256,256] if r['targetEye']==0 else [1152,1664,256,256]):
            x,y,cw,ch=rect;crop=(slice(y,y+ch),slice(x,x+cw));yy,xx=np.mgrid[y:y+ch,x:x+cw];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
            hu,hz=mapped(uv,z[crop],cams[r['targetEye']],r['historyCamera'],plane('history_depth'))
            at=hu*[w,h]/16/np.array(field.shape[1::-1]);conf=sample(field[...,2],at)
            flow=sample(field[...,:2]*field[...,2:3],at)/np.maximum(conf[...,None],1e-8)
            a,ac,_=taps(old,hu);b,bc,_=taps(old,hu+flow/[w,h]);c=conf[...,None]
            linear=a*(1-c)+b*c;detail=ac*(1-c)+bc*c
            mask=(original[crop][...,3]==255)&np.all(original[crop][...,:3]==player[crop][...,:3],-1)
            s={k:score(v,native[crop].astype(float),mask) for k,v in [('motion-linear',linear),('motion-cubic',detail)]}
            record=dict(frame=rec['frame'],rect=rect,scores=s);reports.append(record)
            print(record,flush=True)
    out.write_text(json.dumps(reports,indent=2)+'\n')

if __name__=='__main__':main()
