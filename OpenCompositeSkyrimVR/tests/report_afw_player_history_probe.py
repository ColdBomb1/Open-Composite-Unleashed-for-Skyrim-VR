"""Score a frozen source-only candidate; native targets are evaluation only."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from audit_afw_source_canvas_capture import texture


def report(inputs, baseline, candidate, mesh=None):
    rows=[]
    for case in json.loads((inputs/'manifest.json').read_text())['cases']:
        name=case['name'];ref=inputs/'cpu-reference'/name
        c=texture(baseline/name/'finished-color.afw',(28,)).copy()
        z=texture(baseline/name/'finished-depth.afw',(41,))[:,:,0].copy()
        if mesh:
            # Final candidate composition still precedes loading any native
            # current partner image or mask.
            mc=texture(mesh/name/'player-color.afw',(28,))
            mz=texture(mesh/name/'player-depth.afw',(41,))[:,:,0]
            take=(mc[:,:,3]!=0)&((c[:,:,3]==0)|(mz<z-(2*np.finfo('f4').eps+.15*(1-mz))))
            my,mx=np.where(take)
            np.savez_compressed(candidate/(name+'.npz'),x=mx,y=my,z=mz[my,mx],rgb=mc[my,mx,:3])
        tz=texture(ref/'target-depth.afw',(41,))[:,:,0]
        tc=texture(ref/'target-color.afw',(28,))
        tm=texture(ref/'target-player-mask.afw',(62,))[:,:,0]!=0
        data=np.load(candidate/(name+'.npz'));x,y=data['x'],data['y']
        tol=2*np.finfo('f4').eps+.01*np.maximum(1-tz,0)
        original=c.copy()
        bad=(c[:,:,3]==0)|(np.abs(z-tz)>tol)
        c[y,x,:3]=data['rgb'];c[y,x,3]=128;z[y,x]=data['z']
        after=(c[:,:,3]==0)|(np.abs(z-tz)>tol)
        new=after & ~bad
        fixed=bad & ~after
        # Native target edge distances classify error; never select candidates.
        boundary=np.zeros(tm.shape,dtype=bool)
        for dy,dx in ((0,1),(1,0),(0,-1),(-1,0)):
            boundary|=tm!=np.roll(tm,(dy,dx),(0,1))
        edge=boundary.copy()
        for dy in range(-2,3):
            for dx in range(-2,3):edge|=np.roll(boundary,(dy,dx),(0,1))
        row=dict(name=name,playerPixels=int(tm.sum()),beforePlayerBad=int((bad&tm).sum()),
                 afterPlayerBad=int((after&tm).sum()),newWrongDepth=int(new.sum()),
                 newWrongBeyondTwoPixelPlayerEdge=int((new&~edge).sum()),
                 corrected=int(fixed.sum()),unknownBefore=int((original[:,:,3]==0).sum()),
                 unknownAfter=int((c[:,:,3]==0).sum()))
        rows.append(row);print(json.dumps(row),flush=True)
        indices=np.where(tm)
        crop=(max(0,int(indices[1].min())-20),max(0,int(indices[0].min())-20),
              min(tm.shape[1],int(indices[1].max())+21),min(tm.shape[0],int(indices[0].max())+21))
        a=original[:,:,:3].copy();a[original[:,:,3]==0]=[255,0,255]
        b=c[:,:,:3].copy();b[c[:,:,3]==0]=[255,0,255]
        overlay=(tc[:,:,:3]*.35).astype('u1');overlay[fixed]=[0,255,0];overlay[new]=[255,0,0]
        pics=[Image.fromarray(im).crop(crop) for im in (a,b,tc[:,:,:3],overlay)]
        for pic in pics:pic.thumbnail((850,750))
        pw,ph=pics[0].size;sheet=Image.new('RGB',(pw*2,(ph+25)*2),(25,25,25));draw=ImageDraw.Draw(sheet)
        for i,(pic,label) in enumerate(zip(pics,('Existing replay','Candidate','Withheld native reference','Green: corrected depth; red: newly wrong'))):
            px,py=(i%2)*pw,(i//2)*(ph+25);sheet.paste(pic,(px,py+25));draw.text((px+5,py+5),label,fill='white')
        sheet.save(candidate/(name+'-comparison.png'))
    (candidate/'full-score.json').write_text(json.dumps(dict(cases=rows),indent=2)+'\n')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('inputs','baseline','candidate'):p.add_argument(name,type=Path)
    p.add_argument('--mesh',type=Path)
    a=p.parse_args();a.candidate.mkdir(parents=True,exist_ok=True);report(a.inputs,a.baseline,a.candidate,a.mesh)
