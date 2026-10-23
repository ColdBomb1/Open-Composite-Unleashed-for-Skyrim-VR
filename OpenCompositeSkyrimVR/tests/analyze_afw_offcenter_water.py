"""Locate water residuals in paired captures; native target is scoring only."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from probe_afw_material_correspondence import load, mapped, sample
from analyze_afw_remaining_error import ART, LUMA, box


def main(version):
    out=ART/f'v{version}-direct-render-benchmark/offcenter-review';out.mkdir(exist_ok=True)
    reports=[]
    for folder in sorted((ART/f'v{version}-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r,p=load(folder);depth=p('warped_depth');h,w=depth.shape
        cams=r['reconstruction']['camera']['cameras'];native=p('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        warp=p('warped_world')[...,:3];prior=p('history_color')[...,:3]
        # Process strips to avoid large whole-image projective intermediates.
        wet=np.zeros((h,w),bool);old=np.zeros((h,w,3),np.float32)
        for y in range(0,h,128):
            yy,xx=np.mgrid[y:min(y+128,h),:w];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
            hu,_=mapped(uv,depth[y:y+128],cams[r['targetEye']],r['historyCamera'],p('history_depth'))
            cu,_=mapped(uv,depth[y:y+128],cams[r['targetEye']],cams[r['realEye']],p('source_depth'))
            valid=np.all((hu>.03)&(hu<.97)&(cu>.03)&(cu<.97),-1)
            wet[y:y+128]=valid&(sample(p('history_water'),hu)[...,2]>1)&(sample(p('source_water'),cu)[...,2]>1)
            old[y:y+128]=sample(prior,hu)
        wet &= np.all(p('warped_world')[...,:3]==p('warped_player_composite')[...,:3],-1)
        wet &= p('warped_world')[...,3]>0
        delta=(warp.astype(np.float32)-native)@LUMA
        oldDelta=(old-native)@LUMA
        tiles=[]
        for y in range(0,h-128,64):
            for x in range(0,w-128,64):
                s=(slice(y,y+128),slice(x,x+128));m=wet[s]
                if m.mean()<.9:continue
                tiles.append(dict(rect=[x,y,128,128],mean=float(delta[s][m].mean()),
                    oldMean=float(oldDelta[s][m].mean()),mae=float(np.abs(delta[s][m]).mean())))
        tiles.sort(key=lambda t:t['mean']);selected=[]
        for tile in tiles:
            if all(abs(tile['rect'][0]-q['rect'][0])>=256 or abs(tile['rect'][1]-q['rect'][1])>=256 for q in selected):selected.append(tile)
            if len(selected)==3:break
        sheet=Image.new('RGB',(4*384,3*420),'#17191b');draw=ImageDraw.Draw(sheet)
        for i,t in enumerate(selected):
            x,y,_,_=t['rect'];x=max(0,min(w-384,x-128));y=max(0,min(h-384,y-128));s=(slice(y,y+384),slice(x,x+384));t['previewRect']=[x,y,384,384]
            for j,(name,a) in enumerate([('Native',native),('Generated',warp),('Reprojected history',old),('Error x8',np.clip(np.abs(warp.astype(float)-native)*8,0,255))]):
                draw.text((j*384+5,i*420+5),f'{name}: {x},{y}',fill='white');sheet.paste(Image.fromarray(np.uint8(a[s])),(j*384,i*420+30))
        sheet.save(out/f'{folder.name}-dark-water.png')
        result=dict(capture=folder.name,pixels=int(wet.sum()),mae=float(np.abs(delta[wet]).mean()),
            signed=float(delta[wet].mean()),oldMAE=float(np.abs(oldDelta[wet]).mean()),darkestTiles=selected)
        reports.append(result);print(json.dumps(result),flush=True)
    (out/'report.json').write_text(json.dumps(dict(captures=reports,nativeTargetScoreOnly=True,
        limitation='Diagnostic ranking locates error, not a fitting mask; captures are still frames.'),indent=2)+'\n')


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--version',type=int,default=325);args=parser.parse_args();main(args.version)
