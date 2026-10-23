"""CPU-only whole-scene scoring and independent composition equation check."""
import argparse
import json
from pathlib import Path
import struct
import numpy as np
from PIL import Image,ImageDraw
from audit_afw_source_canvas_capture import texture
from prepare_afw_source_canvas_replay import projection_infinity


def report(inputs,replay,baseline,output):
    output.mkdir(parents=True,exist_ok=False)
    manifest=json.loads((inputs/'manifest.json').read_text());rows=[]
    for case in manifest['cases']:
        sample,eye=case['sample'],case['eye'];name=case['name']
        path=Path(case['referenceMetadata']);m=json.loads(path.read_text())
        x,y,w,h=m['crop'];roi=np.s_[y:y+h,x:x+w]
        assert tuple(m['crop'])==struct.unpack('<4I',(inputs/name/'crop.bin').read_bytes())
        native=texture(path.parent/'world.afw',(28,))[roi]
        nd=texture(path.parent/'depth.afw',(41,))[roi][:,:,0]
        mask=texture(path.parent/'player-mask.afw',(62,))[roi][:,:,0]>0
        folder=replay/f'sample-{sample}'
        color=texture(folder/f'eye-{eye}-composite-color.afw',(28,))
        depth=texture(folder/f'eye-{eye}-composite-depth.afw',(41,))[:,:,0]
        gc=texture(folder/f'eye-{eye}-color.afw',(28,))[roi]
        gd=texture(folder/f'eye-{eye}-depth.afw',(41,))[roi][:,:,0]
        wc=texture(inputs/name/'world-color.afw',(28,));wd=texture(inputs/name/'world-depth.afw',(41,))[:,:,0]
        select=(gd<1)&((wc[:,:,3]==0)|(gd<=wd+np.float32(1e-5)))
        assert np.array_equal(color,np.where(select[:,:,None],gc,wc)), 'GPU composition color differs from independent equation'
        assert np.array_equal(depth,np.where(select,gd,wd)), 'GPU composition depth differs from independent equation'
        old_dir=baseline/f'sample-{sample//4-1}-eye-{eye}'
        old=texture(old_dir/'finished-color.afw',(28,));od=texture(old_dir/'finished-depth.afw',(41,))[:,:,0]
        tol=2*np.finfo('f4').eps+.01*np.maximum(projection_infinity(m)-nd,0)
        def score(c,d,region):
            known=c[:,:,3]>0;same=abs(d-nd)<=tol
            rgb=abs(c[:,:,:3].astype('i2')-native[:,:,:3])
            return dict(pixels=int(region.sum()),unknown=int((region&~known).sum()),
                        wrongOrMissingDepth=int((region&(~known|~same)).sum()),
                        wrongDepth=int((region&known&~same).sum()),
                        knownRGBMAE=float(rgb[region&known].mean()))
        row=dict(name=name,composite={},baseline={},compositionExact=True)
        for label,region in [('all',np.ones_like(mask)),('player',mask),('outsidePlayer',~mask)]:
            row['composite'][label]=score(color,depth,region);row['baseline'][label]=score(old,od,region)
        rows.append(row)
        images=[]
        for c in (native,old,color):
            pic=np.array(c[:,:,:3]);pic[c[:,:,3]==0]=[255,0,255]
            im=Image.fromarray(pic);im.thumbnail((800,800));images.append(im)
        sheet=Image.new('RGB',(2400,830),'#202020');draw=ImageDraw.Draw(sheet)
        for i,(im,label) in enumerate(zip(images,('Native reference','Image warp','Reconstructed world + animated geometry'))):
            sheet.paste(im,(i*800,30));draw.text((i*800+6,6),label+'; unknown magenta',fill='white')
        sheet.save(output/f'{name}.png')
    (output/'report.json').write_text(json.dumps(dict(rows=rows,nativeTargetGPUInputs=0,
        captureComplete=manifest.get('captureComplete',True),selection=manifest.get('selection','full'),
        worldCompositeImplemented=True,qualityValidated=False,performanceRepresentative=False),indent=2)+'\n')
    print(json.dumps(rows))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('inputs','replay','baseline','output'):p.add_argument(n,type=Path)
    a=p.parse_args();report(a.inputs,a.replay,a.baseline,a.output)
