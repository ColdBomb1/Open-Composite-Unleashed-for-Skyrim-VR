"""Fixed-region native-target scoring, not only candidate-selected pixels.

Reports world before player/UI separately. Classification never uses native
target color to choose reconstruction inputs or to hide reconstruction errors.
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter
from prepare_afw_direct_edges import ART, read, write

OUT=ART/'v318-direct-render-benchmark'

def main():
    reports=[]
    for path in sorted((ART/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*/capture.json')):
        r=read(path);fs={f['name']:f for f in r['files']};folder=path.parent
        h,w=fs['warped_world']['height'],fs['warped_world']['width']
        def plane(name):
            f=fs[name];dtype,n={28:(np.uint8,4),41:(np.float32,1)}[f['format']]
            a=np.memmap(folder/f['file'],dtype,'r',shape=(f['height'],f['width'],n))
            return a if n>1 else a[:,:,0]
        before=plane('warped_world');player=plane('warped_player_composite');depth=plane('warped_depth')
        target=plane('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        old=np.memmap(ART/'v317-direct-render-benchmark/recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        new=np.memmap(OUT/'recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        yy,xx=np.ogrid[:h,:w];interior=(xx>w*.03)&(xx<w*.97)&(yy>h*.03)&(yy<h*.97)
        # Frozen V316 coverage/player-composition boundaries used for every
        # variant, so a candidate cannot improve its score by rejecting pixels.
        noPlayer=np.all(before[:,:,:3]==player[:,:,:3],axis=2)
        common=(before[:,:,3]==255)&noPlayer&interior
        regions={'fixed_supported_world':common,'fixed_sky':common&(depth==1),
                 'fixed_lower_world':common&(yy>h*.65),'periphery_world':noPlayer&~interior&(before[:,:,3]>0)}
        report=dict(frame=r['frame'],nativeTargetScoreOnly=True,worldBeforePlayerAndUI=True,regions={})
        for name,mask in regions.items():
            if not mask.any():continue
            scores={}
            for label,a in [('v315',before),('v317',old),('v318',new)]:
                delta=a[:,:,:3].astype(np.float32)-target
                luma=delta@np.array([.2126,.7152,.0722],np.float32)
                scores[label]=dict(rgbMAE=float(np.abs(delta[mask]).mean()),signedLuma=float(luma[mask].mean()),
                    absLumaP95=float(np.percentile(np.abs(luma[mask]),95)))
            report['regions'][name]=dict(pixels=int(mask.sum()),scores=scores)
        destination=OUT/'recorded-appearance'/folder.name
        # Full-frame previews intentionally show unsupported/player areas too.
        for name,a in [('native',target),('history-primary',new[:,:,:3])]:
            Image.fromarray(a).resize((900,900)).save(destination/f'comparison-{name}.png')
        Image.fromarray(np.uint8(np.minimum(np.abs(new[:,:,:3].astype(np.int16)-target)*8,255))).resize((900,900)).save(destination/'comparison-error-x8.png')
        write(destination/'fixed-region-score.json',report);reports.append(report)
    write(OUT/'fixed-region-scores.json',dict(captures=reports,limitation='Two frozen same-frame native target references. No temporal sequence, pixel equality, live flashing or game performance certification. Existing player/UI not rerendered offline.'))
    print(json.dumps(reports,indent=2))

if __name__=='__main__':main()
