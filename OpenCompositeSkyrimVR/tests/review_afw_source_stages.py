"""Display captured source stages with a fixed HDR display transform (diagnostic only)."""
import json
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from analyze_afw_source_evidence import read_plane
from probe_afw_material_correspondence import load, sample
from probe_afw_history_filters import between, project


def main(root):
    out=root.parent/'source-review';out.mkdir(exist_ok=True)
    for phase in (0,1,2,5):
        paths=sorted(root.glob(f'{phase}-*/capture.json'))[:2]
        sheet=Image.new('RGB',(896*2,(384+24)*4),'#181818');d=ImageDraw.Draw(sheet)
        for col,path in enumerate(paths):
            r=json.loads(path.read_text());fs={f['name']:f for f in r['files']}
            for row,name in enumerate(('water-current','water-blended','final','water-mask')):
                a=read_plane(path.parent,fs[name+'-0'])[...,:3]
                if name.startswith('water-') and name!='water-mask':
                    a=np.power(np.clip(a*2,0,1),1/2.2)
                image=Image.fromarray(np.uint8(np.clip(a,0,1)*255))
                x,y=col*896,row*408
                d.text((x+5,y+5),f'{path.parent.name} {name}'+(' (HDR x2, gamma 2.2)' if name in ('water-current','water-blended') else ''),fill='white')
                sheet.paste(image,(x,y+24))
        sheet.save(out/f'phase-{phase}.png')
    print(out)
    # Locate the user's V325 markings in each new capture using water geometry.
    prior=root.parents[2]/'v325-direct-render-benchmark/runtime/captures/reduced-4318-eye0'
    pr,plane=load(prior);camera=pr['reconstruction']['camera']['cameras'][pr['targetEye']]
    z=plane('warped_depth');h,w=z.shape
    x,y,cw,ch=500,1395,700,190
    yy,xx=np.mgrid[y:y+ch,x:x+cw];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
    for phase in (0,1,2,5):
        path=sorted(root.glob(f'{phase}-*/capture.json'))[0];r=json.loads(path.read_text())
        fs={f['name']:f for f in r['files']};info=fs['water-current-0']
        pu,_=project(uv,z[y:y+ch,x:x+cw],between(camera,r['camera']))
        local=(pu*[w,h]-[info['x']-r['eye']*w,info['y']])/[info['width'],info['height']]
        valid=np.all((local>0)&(local<1),-1)
        sheet=Image.new('RGB',(cw*2,(ch*2+24)*3),'#181818');d=ImageDraw.Draw(sheet)
        for row,name in enumerate(('water-current','water-blended','final')):
            a=sample(read_plane(path.parent,fs[name+'-0'])[...,:3],local)
            if name!='final':a=np.power(np.clip(a*2,0,1),1/2.2)
            a[~valid]=0
            d.text((5,row*(ch*2+24)+5),f'{path.parent.name}: {name} - geometry mapped to marked V325 area; black = outside capture',fill='white')
            sheet.paste(Image.fromarray(np.uint8(np.clip(a,0,1)*255)).resize((cw*2,ch*2)),(0,row*(ch*2+24)+24))
        sheet.save(out/f'marked-phase-{phase}.png')


if __name__=='__main__':
    import argparse
    p=argparse.ArgumentParser();p.add_argument('root',type=Path);main(p.parse_args().root)
