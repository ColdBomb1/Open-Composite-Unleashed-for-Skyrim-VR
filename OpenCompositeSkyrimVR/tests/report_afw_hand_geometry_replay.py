"""CPU-only validation of original-vertex shape replay; native targets never GPU inputs."""
import argparse
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from audit_afw_source_canvas_capture import texture


def report(audit, replay, output):
    output.mkdir(parents=True,exist_ok=False)
    captures=json.loads((audit/'audit.json').read_text())['frames']
    rows=[]
    for frame in captures:
        sample=frame['sample']
        packed=texture(replay/f'sample-{sample}/stereo-depth.afw',(41,))[:,:,0]
        for source in frame['sourceFrames']:
            path=Path(source);m=json.loads(path.read_text());eye=m['eye'];w=m['sourceWidth'];h=m['sourceHeight']
            geometry=texture(replay/f'sample-{sample}/eye-{eye}-depth.afw',(41,))[:,:,0]
            native=texture(path.parent/'depth.afw',(41,))[:,:,0]
            mask=texture(path.parent/'player-mask.afw',(62,))[:,:,0]>0
            x,y,cw,ch=m['crop'];roi=np.s_[y:y+ch,x:x+cw]
            assert geometry.shape==native.shape==(h,w) and np.isfinite(geometry).all()
            stereo=packed[:,eye*w:(eye+1)*w]
            both=(stereo<1)&(geometry<1)
            raster_error=np.abs(stereo-geometry)
            present=geometry<1;visible=present&(geometry<=native+1e-5)
            error=np.abs(geometry-native)
            row=dict(sample=sample,eye=eye,controlSequence=m['controlSequence'],
                     stereoMonoDifferentPixels=int(np.count_nonzero(stereo!=geometry)),
                     stereoMonoDepthMaxError=float(np.max(np.abs(stereo-geometry))),
                     stereoMonoCoverageMismatchPixels=int(np.count_nonzero((stereo<1)!=(geometry<1))),
                     stereoMonoCommonDepthMismatchPixels=int(np.count_nonzero(both&(raster_error>1e-5))),
                     stereoMonoCommonDepthMaxError=float(raster_error[both].max()) if both.any() else 0,
                     playerMaskPixels=int(mask[roi].sum()),
                     playerMaskMissingShapePixels=int((mask&~present)[roi].sum()),
                     playerMaskDepthMismatchPixels=int((mask&present&(error>1e-5))[roi].sum()),
                     visibleShapeOutsideMask=int((visible&~mask)[roi].sum()),
                     matchingPlayerDepthPixels=int((mask&present&(error<=1e-5))[roi].sum()))
            rows.append(row)
            if sample in (4,8):
                color=texture(path.parent/'world.afw',(28,29))[:,:,:3]
                yy,xx=np.where(mask[roi]|present[roi]);assert len(xx)
                left=max(0,int(xx.min())-20);top=max(0,int(yy.min())-20)
                right=min(cw,int(xx.max())+20);bottom=min(ch,int(yy.max())+20)
                hand=np.s_[y+top:y+bottom,x+left:x+right]
                overlay=np.array(color[hand]);gm=present[hand];hm=mask[hand]
                overlay[hm&~gm]=[255,40,20];overlay[gm&~hm]=[30,150,255]
                overlay[hm&gm&(error[hand]>1e-5)]=[255,0,255]
                g=np.repeat(np.where(gm,200,20).astype('u1')[:,:,None],3,axis=2)
                images=[Image.fromarray(np.asarray(color[hand])),Image.fromarray(g),Image.fromarray(overlay)]
                for im in images:im.thumbnail((600,750))
                sheet=Image.new('RGB',(sum(im.width for im in images),max(im.height for im in images)+30),'#202020');draw=ImageDraw.Draw(sheet);at=0
                for im,label in zip(images,['Native finished world','Vertex-only shape','Red: missing, blue: extra, magenta: depth mismatch']):
                    sheet.paste(im,(at,30));draw.text((at+5,6),label,fill='white');at+=im.width
                sheet.save(output/f'sample-{sample}-eye-{eye}.png')
    result=dict(rows=rows,nativeTargetGPUInputs=0,pixelMaterialReplay=False,qualityValidated=False,performanceRepresentative=False)
    (output/'report.json').write_text(json.dumps(result,indent=2)+'\n')
    keys=['playerMaskPixels','playerMaskMissingShapePixels','playerMaskDepthMismatchPixels','visibleShapeOutsideMask','matchingPlayerDepthPixels']
    print(json.dumps({**{k:sum(r[k] for r in rows) for k in keys},'stereoMonoMaxError':max(r['stereoMonoDepthMaxError'] for r in rows)}))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for arg in ('audit','replay','output'):p.add_argument(arg,type=Path)
    a=p.parse_args();report(a.audit,a.replay,a.output)
