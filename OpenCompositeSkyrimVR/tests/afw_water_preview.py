"""Make review images of the offline control, retaining captured player/UI.

Only unobscured water pixels from the control replace the captured world.
Neither a native partner nor a painted replacement feeds the prototype.
"""
import json
from pathlib import Path
import numpy as np
from PIL import Image,ImageDraw,ImageFont

ROOT=Path(__file__).resolve().parents[2]
BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v287-water-detail'
RUN=BASE/'runtime/42148-100762625'
OUT=BASE/'offline-preview'


def main():
    OUT.mkdir(exist_ok=True);frame=2747;w=h=3647
    rgba=lambda p:np.fromfile(p,dtype='u1').reshape(h,w,4)
    current_left=rgba(RUN/'pair-frames'/f'{frame}-eye0-color.bin')
    current=rgba(RUN/'pair-frames'/f'{frame}-eye1-color.bin')
    world=rgba(RUN/'warped-frames'/f'{frame}-eye1-world.bin')
    baseline=rgba(BASE/'water-depth-controls/surface'/f'{frame}-eye1-world.bin')
    candidate=rgba(BASE/'shore-disparity-controls'/f'{frame}-optical_visible.bin')
    native_left=rgba(RUN/'submission-frames'/f'{frame}-eye0-native.bin')
    native=rgba(RUN/'submission-frames'/f'{frame}-eye1-native.bin')
    proposed=(candidate[:,:,:3]!=baseline[:,:,:3]).any(2)
    unobscured=(current[:,:,:3]==world[:,:,:3]).all(2)&(world[:,:,3]==255)
    apply=proposed&unobscured;preview=current.copy();preview[apply,:3]=candidate[apply,:3]
    pairs={'native':(native_left,native),'current':(current_left,current),'prototype':(current_left,preview)}
    rows=[json.loads(l) for l in (RUN/'compact-scene.jsonl').open()]
    parameters=next(r['parameters'] for r in rows if r.get('event')=='finished_frame_warp' and r['frame']==frame)
    fovs=[np.asarray(parameters['source']),np.asarray(parameters['target'])]
    common=np.array([max(v[0] for v in fovs),min(v[1] for v in fovs),min(v[2] for v in fovs),max(v[3] for v in fovs)])
    def matched(a,fov,size=1600):
        rect=((common[[0,2,1,3]]-fov[[0,2,0,2]])/(fov[[1,3,1,3]]-fov[[0,2,0,2]]))*[w,h,w,h]
        return Image.fromarray(a[:,:,:3]).transform((size,size),Image.Transform.EXTENT,tuple(rect),Image.Resampling.BICUBIC)
    for name,(left,right) in pairs.items():
        Image.fromarray(right[:,:,:3]).save(OUT/f'{name}-right-full.png')
        eyes=[matched(left,fovs[0]),matched(right,fovs[1])]
        for cross in (False,True):
            image=Image.new('RGB',(3200,1600));order=eyes[::-1] if cross else eyes
            image.paste(order[0],(0,0));image.paste(order[1],(1600,0));image.save(OUT/f"{name}-{'cross-eyed' if cross else 'parallel'}.png")
    try:font=ImageFont.truetype('C:/Windows/Fonts/segoeui.ttf',22)
    except OSError:font=None
    # Same target-eye crop, deliberately large enough to retain texture detail.
    crop=(1300,1850,2700,3250);size=720
    comparison=Image.new('RGB',(size*3,size+64),(20,22,26));draw=ImageDraw.Draw(comparison)
    for i,(name,label) in enumerate([('native','Native reference'),('current','Last test (V287)'),('prototype','Offline prototype')]):
        picture=Image.open(OUT/f'{name}-right-full.png').crop(crop).resize((size,size),Image.Resampling.LANCZOS)
        comparison.paste(picture,(i*size,64));draw.text((i*size+16,18),label,font=font,fill='white')
    comparison.save(OUT/'shoreline-comparison.png')
    # Animated change in the identical crop; no camera motion or changing water.
    toggle=[]
    for name,label in [('current','Last test (V287)'),('prototype','Offline prototype')]:
        picture=Image.new('RGB',(1000,1050),(20,22,26));picture.paste(Image.open(OUT/f'{name}-right-full.png').crop(crop).resize((1000,1000)),(0,50))
        ImageDraw.Draw(picture).text((14,10),label,font=font,fill='white');toggle.append(picture)
    toggle[0].save(OUT/'shoreline-toggle.gif',save_all=True,append_images=toggle[1:],duration=1600,loop=0)
    report=dict(frame=frame,sourceEye=0,targetEye=1,prototype='optical_visible CPU control',renderingCertified=False,
        worldOnlyChanges=True,proposedPixels=int(proposed.sum()),shownPixels=int(apply.sum()),occludedOrUncertainPixelsRetained=int((proposed&~unobscured).sum()),
        stereoCommonFov=common.tolist(),nativeUsedForScoringOrReferenceOnly=True)
    (OUT/'preview.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report,indent=2))


if __name__=='__main__':main()
