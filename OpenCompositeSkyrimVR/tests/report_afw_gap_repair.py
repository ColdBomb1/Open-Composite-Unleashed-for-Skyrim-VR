"""Score bounded estimates independently; native target images remain CPU-only."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from audit_afw_source_canvas_capture import texture
from prepare_afw_source_canvas_replay import projection_infinity


def report(inputs, baseline, repaired, output):
    output.mkdir(parents=True, exist_ok=False)
    result=json.loads((repaired/'result.json').read_text())
    assert result['gapRepairEnabled'] and result['nativeTargetGPUInputs']==0
    rows=[]
    for case in json.loads((inputs/'manifest.json').read_text())['cases']:
        sample,eye=case['sample'],case['eye'];folder=f'sample-{sample}'
        name=f'eye-{eye}-composite-'
        original=texture(baseline/folder/(name+'color.afw'),(28,))
        original_depth=texture(baseline/folder/(name+'depth.afw'),(41,))[:,:,0]
        color=texture(repaired/folder/(name+'color.afw'),(28,))
        depth=texture(repaired/folder/(name+'depth.afw'),(41,))[:,:,0]
        known=original[:,:,3]>0;estimated=(original[:,:,3]==0)&(color[:,:,3]>0)
        assert np.array_equal(original[known],color[known]),'repair altered known color'
        assert np.array_equal(original_depth[known],depth[known]),'repair altered known depth'
        assert np.all(color[estimated,3]==64),'estimates lost their provenance'
        path=Path(case['referenceMetadata']);m=json.loads(path.read_text());x,y,w,h=m['crop'];roi=np.s_[y:y+h,x:x+w]
        native=texture(path.parent/'world.afw',(28,))[roi]
        nd=texture(path.parent/'depth.afw',(41,))[roi][:,:,0]
        mask=texture(path.parent/'player-mask.afw',(62,))[roi][:,:,0]>0
        pd=texture(repaired/folder/f'eye-{eye}-depth.afw',(41,))[roi][:,:,0]
        wc=texture(inputs/case['name']/'world-color.afw',(28,))
        wd=texture(inputs/case['name']/'world-depth.afw',(41,))[:,:,0]
        player=(pd<1)&((wc[:,:,3]==0)|(pd<=wd+np.float32(1e-5)))
        assert np.array_equal(depth[player],pd[player]),'repair changed player shape'
        assert np.array_equal(color[~estimated],original[~estimated]),'unexpected non-estimate change'
        tolerance=2*np.finfo('f4').eps+.01*np.maximum(projection_infinity(m)-nd,0)
        error=abs(color[:,:,:3].astype('i2')-native[:,:,:3])
        row=dict(name=case['name'],knownPixelsPreserved=True,playerShapePreserved=True)
        for label,region in [('player',mask),('world',~mask)]:
            filled=estimated&region
            row[label]=dict(unknownBefore=int((~known&region).sum()),remainingUnknown=int(((color[:,:,3]==0)&region).sum()),
                estimated=int(filled.sum()),matchingDepth=int((filled&(abs(depth-nd)<=tolerance)).sum()),
                wrongDepth=int((filled&(abs(depth-nd)>tolerance)).sum()),
                estimateRGBMAE=float(error[filled].mean()) if filled.any() else None,
                estimateBadRGB=int((filled&(error.max(2)>30)).sum()))
        rows.append(row)
        panels=[]
        for c in [native,original,color]:
            image=np.array(c[:,:,:3]);image[c[:,:,3]==0]=[255,0,255]
            im=Image.fromarray(image);im.thumbnail((800,800));panels.append(im)
        provenance=np.array(color[:,:,:3]);provenance[estimated]=[0,220,255];provenance[color[:,:,3]==0]=[255,0,255]
        im=Image.fromarray(provenance);im.thumbnail((800,800));panels.append(im)
        sheet=Image.new('RGB',(1600,1660),'#202020');draw=ImageDraw.Draw(sheet)
        for i,(im,label) in enumerate(zip(panels,['Native reference (CPU only)','Before; unknown magenta','Bounded estimates','Estimated cyan; unresolved magenta'])):
            xx=(i%2)*800;yy=(i//2)*830;sheet.paste(im,(xx,yy+30));draw.text((xx+5,yy+5),label,fill='white')
        sheet.save(output/f'{case["name"]}.png')
    summary={}
    for region in ['player','world']:
        summary[region]={k:sum(r[region][k] for r in rows) for k in ['unknownBefore','remainingUnknown','estimated','matchingDepth','wrongDepth','estimateBadRGB']}
    result=dict(rows=rows,summary=summary,nativeTargetGPUInputs=0,completedPrefixOnly=result.get('completedPrefixOnly',False),estimatesNotObservedSurfaces=True,qualityValidated=False,performanceRepresentative=False)
    (output/'report.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['inputs','baseline','repaired','output']:p.add_argument(name,type=Path)
    a=p.parse_args();report(a.inputs,a.baseline,a.repaired,a.output)
