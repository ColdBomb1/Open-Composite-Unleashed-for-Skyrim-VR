"""Score fixed native-reference regions and inspect retained-detail tradeoffs."""
import argparse
import json
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from analyze_afw_remaining_error import ART
from probe_afw_history_filters import score


def main(variant,version=319):
    root=ART/f'v{version}-direct-render-benchmark'/variant
    previous=json.loads((ART/'v318-direct-render-benchmark/offline-review/remaining-error.json').read_text())
    font=ImageFont.truetype('C:/Windows/Fonts/arial.ttf',19)
    results=[]
    for record in previous['captures']:
        folder=next((ART/'v316-direct-render-benchmark/runtime/captures').glob(f'native-fed-{record["frame"]}-*'))
        capture=json.loads((folder/'capture.json').read_text());fs={f['name']:f for f in capture['files']}
        w,h=fs['warped_world']['width'],fs['warped_world']['height']
        def plane(name):
            f=fs[name];return np.memmap(folder/f['file'],np.uint8,'r',shape=(f['height'],f['width'],4))
        n=plane('native_world_atlas')[:,capture['targetEye']*w:(capture['targetEye']+1)*w,:3]
        orig=plane('warped_world');player=plane('warped_player_composite')
        old=np.memmap(ART/'v318-direct-render-benchmark/recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        new=np.memmap(root/'recorded-appearance'/folder.name/'candidate.bin',np.uint8,'r',shape=(h,w,4))
        mask=(orig[:,:,3]==255)&np.all(orig[:,:,:3]==player[:,:,:3],-1)
        margin=int(np.ceil(min(w,h)*.03));mask[:margin]=mask[-margin:]=False;mask[:,:margin]=mask[:,-margin:]=False
        r=dict(frame=record['frame'],ownershipExact=bool(np.array_equal(old[:,:,3],new[:,:,3])),regions={},fixedMAE={})
        for name,a in [('v318',old),('candidate',new)]:
            r['fixedMAE'][name]=float(np.abs(a[:,:,:3].astype(np.int16)-n)[mask].mean())
        sheet=Image.new('RGB',(384*3,50+3*425),'#181b20');draw=ImageDraw.Draw(sheet)
        for col,label in enumerate(['Native target','V318 bilinear',variant or f'V{version} candidate']):draw.text((col*384+6,10),label,font=font,fill='white')
        for row,(label,region) in enumerate(record['regions'].items()):
            x,y,cw,ch=region['rect'];crop=(slice(y,y+ch),slice(x,x+cw));m=mask[crop]
            r['regions'][label]={name:score(a[crop][:,:,:3].astype(float),n[crop].astype(float),m) for name,a in [('v318',old),('candidate',new)]}
            at=50+row*425;draw.text((6,at),label+' | 1:1 pixels',font=font,fill='white')
            for col,a in enumerate([n,old[:,:,:3],new[:,:,:3]]):sheet.paste(Image.fromarray(a[crop]),(col*384,at+32))
        sheet.save(root/f'{folder.name}-detail.png')
        results.append(r)
    (root/'quality.json').write_text(json.dumps(results,indent=2)+'\n')
    for r in results:
        print(r['frame'],'alpha exact',r['ownershipExact'],'fixed MAE',r['fixedMAE'])
        for label,s in r['regions'].items():
            print(label, {name:{k:round(v[k],4) for k in ('mae','contrast','ssim','p95')} for name,v in s.items()})


if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('variant',nargs='?',default='');p.add_argument('--version',type=int,default=319)
    a=p.parse_args();main(a.variant,a.version)
