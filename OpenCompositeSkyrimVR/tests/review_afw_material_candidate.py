"""Fixed-mask whole-scene and worst-region review, not just favorable water crops."""
import json
import hashlib
import argparse
from pathlib import Path
import numpy as np
from PIL import Image,ImageDraw,ImageFont
from analyze_afw_remaining_error import ART,LUMA,box
from probe_afw_material_correspondence import load

ROOT=ART/'v320-direct-render-benchmark'

def digest(path):
    with path.open('rb') as stream:return hashlib.file_digest(stream,'sha256').hexdigest()

def main(reference_version=318,candidate_version=320):
    records=[];font=ImageFont.truetype('C:/Windows/Fonts/arial.ttf',17)
    for folder in sorted((ART/'v316-direct-render-benchmark/runtime/captures').glob('native-fed-*')):
        r,p=load(folder);h,w=p('warped_depth').shape;dest=ROOT/'recorded-appearance'/folder.name
        reference=ART/f'v{reference_version}-direct-render-benchmark'
        if reference_version==321:reference=reference/'footprint'
        oldPath=reference/'recorded-appearance'/folder.name/'candidate.bin'
        assert digest(dest/'reference.bin')==digest(oldPath),'A/B control differs from immutable reference'
        old=np.memmap(oldPath,np.uint8,'r',shape=(h,w,4));new=np.memmap(dest/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        native=p('native_world_atlas')[:,r['targetEye']*w:(r['targetEye']+1)*w,:3]
        original=p('warped_world');player=p('warped_player_composite')
        mask=(original[...,3]==255)&np.all(original[...,:3]==player[...,:3],-1)
        margin=int(np.ceil(min(w,h)*.03));mask[:margin]=mask[-margin:]=False;mask[:,:margin]=mask[:,-margin:]=False
        assert np.array_equal(old[...,3],new[...,3])
        a=(old[...,:3].astype(np.float32)-native)@LUMA;b=(new[...,:3].astype(np.float32)-native)@LUMA
        scales={};filtered=None
        for rad in (0,4,16):
            clean=box(mask.astype(np.float32),rad)>.99999;aa=box(a,rad);bb=box(b,rad)
            scales[str(rad)]={name:dict(mae=float(np.abs(v[clean]).mean()),p95=float(np.percentile(np.abs(v[clean]),95)),
                signed=float(v[clean].mean())) for name,v in [(f'v{reference_version}',aa),('candidate',bb)]}
            if rad==4:filtered=(aa,bb,clean)
        aa,bb,clean=filtered;tiles=[]
        for y in range(128,h-255,128):
            for x in range(128,w-255,128):
                s=(slice(y,y+128),slice(x,x+128));m=clean[s]
                if m.mean()<.98:continue
                before=float(np.abs(aa[s][m]).mean());after=float(np.abs(bb[s][m]).mean())
                tiles.append(dict(rect=[x,y,128,128],before=before,after=after,change=after-before))
        tiles.sort(key=lambda t:t['change'],reverse=True)
        chosen=[]
        for t in tiles:
            x,y,_,_=t['rect']
            if all(abs(x-q['rect'][0])>=256 or abs(y-q['rect'][1])>=256 for q in chosen):chosen.append(t)
            if len(chosen)==6:break
        sheet=Image.new('RGB',(3*256,6*180+45),'#191b20');draw=ImageDraw.Draw(sheet)
        for i,title in enumerate(('Native target',f'V{reference_version} baseline',f'V{candidate_version} candidate')):draw.text((i*256+4,8),title,font=font,fill='white')
        for row,t in enumerate(chosen):
            x,y,_,_=t['rect'];s=(slice(y,y+128),slice(x,x+256));top=45+row*180
            draw.text((4,top),f'Worst regression {row+1}: low-frequency error {t["before"]:.3f} -> {t["after"]:.3f}',font=font,fill='white')
            for col,img in enumerate((native,old[...,:3],new[...,:3])):sheet.paste(Image.fromarray(img[s]),(col*256,top+26))
        sheet.save(ROOT/f'{folder.name}-worst-regressions.png')
        rec=dict(capture=folder.name,fixedSupportPixels=int(mask.sum()),controlVersion=reference_version,controlExact=True,coverageExact=True,
            lowFrequencyError=scales,worstRegressions=chosen,tilesImproved=sum(t['change']<0 for t in tiles),tiles=len(tiles),
            maximumTileRegression=tiles[0]['change'],maximumTileImprovement=min(t['change'] for t in tiles))
        records.append(rec);print(folder.name,scales,'max tile regression',tiles[0]['change'],flush=True)
    result=dict(nativeTargetInputs=0,temporalCapture=False,limitations=['Two native reference stills, not a live flashing measurement.',
        'Fixed mask excludes player and the original unsupported world; independent synthetic/runtime checks cover ownership.'],captures=records)
    (ROOT/'whole-scene-review.json').write_text(json.dumps(result,indent=2)+'\n')

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--version',type=int,default=320)
    parser.add_argument('--variant',default='');parser.add_argument('--reference-version',type=int,default=318)
    args=parser.parse_args()
    if args.variant and Path(args.variant).name!=args.variant:raise ValueError('variant must be a single directory name')
    ROOT=ART/f'v{args.version}-direct-render-benchmark'/args.variant
    main(args.reference_version,args.version)
