"""Fixed source-defined water bands, comparing V320 with the selected candidate.

Only the two native-fed captures contain target truth. The mask never uses
target color or candidate error. No reduced capture is treated as a reference.
"""
import argparse
import json
import numpy as np
from PIL import Image, ImageDraw
from analyze_afw_remaining_error import ART, box
from probe_afw_material_correspondence import load, mapped, sample
from probe_afw_history_filters import score


def main(version,variant,reference_version=320):
    root=ART/f'v{version}-direct-render-benchmark'/variant
    records=[]
    for folder in sorted((ART/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r,p=load(folder);depth=p('warped_depth');h,w=depth.shape;cams=r['reconstruction']['camera']['cameras']
        native=p('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        reference=ART/f'v{reference_version}-direct-render-benchmark'
        if reference_version==321:reference=reference/'footprint'
        old=np.memmap(reference/'recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        new=np.memmap(root/'recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        assert np.array_equal(old[...,3],new[...,3])
        fields=[np.fromfile(base/'recorded-appearance'/folder.name/'material-field.bin',np.float16).reshape((h+15)//16,(w+15)//16,4).astype(float)
                for base in [reference,root]]
        x,y,cw,ch=(650 if r['targetEye']==0 else 0),1150,1800,600
        crop=(slice(y,y+ch),slice(x,x+cw));yy,xx=np.mgrid[y:y+ch,x:x+cw];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
        hu,hz=mapped(uv,depth[crop],cams[r['targetEye']],r['historyCamera'],p('history_depth'))
        cu,cz=mapped(uv,depth[crop],cams[r['targetEye']],cams[r['realEye']],p('source_depth'))
        wet=(sample(p('history_water'),hu)[...,2]>1)&(sample(p('source_water'),cu)[...,2]>1)
        mask=(box(wet.astype(float),8)>.99999)&(old[crop][...,3]>0)&(new[crop][...,3]>0)
        # Match the established fixed player exclusion. No output error is used.
        mask &= np.all(p('warped_world')[crop][...,:3]==p('warped_player_composite')[crop][...,:3],-1)
        guard=int(np.ceil(w*.03));mask &= (xx>=guard)&(xx<w-guard)&(yy>=guard)&(yy<h-guard)
        confidence=[sample(f[...,2],hu*[w,h]/16/np.array(f.shape[1::-1])) for f in fields]
        result=dict(capture=folder.name,bands=[],coverageExact=True,nativeTargetScoreOnly=True)
        for dy in range(0,ch,100):
            cut=(slice(dy,dy+100),slice(None));m=mask[cut]
            result['bands'].append(dict(rect=[x,y+dy,cw,100],pixels=int(m.sum()),
                scores={key:score(a[crop][cut][...,:3].astype(float),native[crop][cut].astype(float),m) for key,a in [(f'v{reference_version}',old),('candidate',new)]},
                meanMotionConfidence=[float(c[cut][m].mean()) for c in confidence],
                zeroMotionPercent=[float((c[cut][m]<.01).mean()*100) for c in confidence]))
        records.append(result)
        for band in result['bands']:print(folder.name,band['rect'][1],{k:round(v['mae'],5) for k,v in band['scores'].items()},flush=True)
        # Distant water at original pixel scale, not a downsampled whole scene.
        sx=1000 if r['targetEye']==0 else 100;sy=1230;sc=(slice(sy,sy+300),slice(sx,sx+600))
        sheet=Image.new('RGB',(1200,3*330),'#181b20');draw=ImageDraw.Draw(sheet)
        for i,(label,img) in enumerate([('Native target',native),(f'V{reference_version}',old[...,:3]),('Candidate',new[...,:3])]):
            a=img[sc];draw.text((8,i*330+8),label+' | right: difference x8',fill='white')
            sheet.paste(Image.fromarray(a),(0,i*330+30))
            sheet.paste(Image.fromarray(np.clip(np.abs(a.astype(float)-native[sc])*8,0,255).astype(np.uint8)),(600,i*330+30))
        sheet.save(root/f'{folder.name}-distant-water.png')
    (root/'distant-water-review.json').write_text(json.dumps(dict(captures=records,referenceVersion=reference_version,temporalCapture=False,
        limitation='Two static native-fed views; distant-water temporal behavior still needs a live confirmation.'),indent=2)+'\n')


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--version',type=int,default=321);parser.add_argument('--variant',default='')
    parser.add_argument('--reference-version',type=int,default=320)
    args=parser.parse_args();main(args.version,args.variant,args.reference_version)
