"""Trace the user's marked V325 water patches through recorded stages.

Diagnostic regions only; these coordinates never select runtime behavior.
"""
import json
import numpy as np
from PIL import Image, ImageDraw
from probe_afw_material_correspondence import load, mapped, sample
from analyze_afw_remaining_error import ART
from probe_afw_history_filters import between, project


def main():
    root=ART/'v325-direct-render-benchmark'
    name='reduced-4318-eye0'
    r,p=load(root/'runtime/captures'/name)
    depth=p('warped_depth');h,w=depth.shape
    # Annotation coordinates were on an unscaled crop with a 30px label.
    x,y,cw,ch=500,1395,700,190
    s=(slice(y,y+ch),slice(x,x+cw))
    yy,xx=np.mgrid[y:y+ch,x:x+cw];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
    cams=r['reconstruction']['camera']['cameras'];target=cams[r['targetEye']]
    hu,_=mapped(uv,depth[s],target,r['historyCamera'],p('history_depth'))
    cu,_=mapped(uv,depth[s],target,cams[r['realEye']],p('source_depth'))
    current=p('native_world_atlas')[:,r['realEye']*w:(r['realEye']+1)*w,:3]
    arrays=[('Generated final',p('generated_final')[s][...,:3]),
        ('Before UI / player composite',p('warped_player_composite')[s][...,:3]),
        ('Warped world before player',p('warped_world')[s][...,:3]),
        ('History color / depth reprojection',sample(p('history_color')[...,:3],hu)),
        ('Current real color / depth reprojection',sample(current,cu))]
    nr,np_=load(root/'runtime/captures/native-fed-3524-eye0')
    nu,_=mapped(uv,depth[s],target,nr['reconstruction']['camera']['cameras'][nr['realEye']],np_('source_depth'))
    native=np_('native_world_atlas')[:,nr['realEye']*w:(nr['realEye']+1)*w,:3]
    arrays.append(('Earlier fully native real eye (different time; geometry aligned)',sample(native,nu)))
    sheet=Image.new('RGB',(cw*2,(ch*2+30)*len(arrays)),'#181818');d=ImageDraw.Draw(sheet)
    for i,(label,a) in enumerate(arrays):
        d.text((5,i*(ch*2+30)+5),label,fill='white')
        sheet.paste(Image.fromarray(np.uint8(np.clip(a,0,255))).resize((cw*2,ch*2)),(0,i*(ch*2+30)+30))
    out=root/'offcenter-review';sheet.save(out/'marked-triangles-stages.png')
    # Source maps in the marked target region; no target colors drive a repair.
    fs={f['name']:f for f in r['files']}
    def motion(name):
        f=fs[name];return np.memmap(root/'runtime/captures'/name_capture/f['file'],np.float16,'r',shape=(h,w,2))
    name_capture=name
    panels=[]
    for title,lookup,camera,prefix in [('History',hu,r['historyCamera'],'history'),('Current',cu,cams[r['realEye']],'source')]:
        q=np.clip((lookup*[w,h]).astype(int),0,[w-1,h-1]);z=p(prefix+'_depth')[q[...,1],q[...,0]]
        at=(q+.5)/[w,h];previous=dict(vp=camera['previousVP'],origin=camera['previousOrigin'])
        previous_uv,_=project(at,z,between(camera,previous))
        game=motion(prefix+'_motion')[q[...,1],q[...,0]].astype(float)
        residual=np.linalg.norm((previous_uv-at-game)*[w,h],axis=-1)
        wet=p(prefix+'_water')[q[...,1],q[...,0]]
        # Low depth curvature highlights mesh / surface discontinuities.
        pixels=np.column_stack([q[...,0].ravel(),q[...,1].ravel(),np.ones(cw*ch)])
        mask=wet[...,2].ravel()>1
        plane=np.linalg.lstsq(pixels[mask],z.ravel()[mask],rcond=None)[0]
        dz=z-(pixels@plane).reshape(ch,cw)
        rgb=lambda v:np.repeat(v[...,None],3,axis=-1)
        panels.extend([(title+' raw water material channels',wet[...,:3]),
            (title+' water depth departure (signed, x1e8)',rgb(np.clip(128+dz*1e8,0,255))),
            (title+' camera/game motion residual (white = 1 pixel)',rgb(np.clip(residual*255,0,255)))])
    sheet=Image.new('RGB',(cw*2,(ch*2+30)*len(panels)),'#181818');d=ImageDraw.Draw(sheet)
    for i,(label,a) in enumerate(panels):
        d.text((5,i*(ch*2+30)+5),label,fill='white')
        sheet.paste(Image.fromarray(np.uint8(np.clip(a,0,255))).resize((cw*2,ch*2)),(0,i*(ch*2+30)+30))
    sheet.save(out/'marked-triangles-inputs.png')
    report=dict(worldPlayerChanged=int(np.any(arrays[1][1]!=arrays[2][1],-1).sum()),
        uiChanged=int(np.any(arrays[0][1]!=arrays[1][1],-1).sum()),
        historyPixelBounds=[(hu*[w,h]).min(axis=(0,1)).tolist(),(hu*[w,h]).max(axis=(0,1)).tolist()],
        currentPixelBounds=[(cu*[w,h]).min(axis=(0,1)).tolist(),(cu*[w,h]).max(axis=(0,1)).tolist()],
        rect=[x,y,cw,ch],markedRegions=[])
    for rx,ry,rw,rh in [(525,1427,189,103),(795,1408,145,92),(1050,1400,115,55)]:
        local=(slice(ry-y,ry-y+rh),slice(rx-x,rx-x+rw))
        wet=sample(p('history_water'),hu[local])[...,2]>1
        row=dict(rect=[rx,ry,rw,rh],wetPixels=int(wet.sum()))
        for title,index in [('history',3),('currentOtherEye',4)]:
            a=arrays[0][1][local].astype(float);b=arrays[index][1][local]
            row[title+'RGBMAE']=float(np.abs(a-b)[wet].mean())
        row['playerChangedPixels']=int(np.any(arrays[1][1][local]!=arrays[2][1][local],-1).sum())
        report['markedRegions'].append(row)
    report['finding']='Marked boundaries are visible in pre-warp historical native color and earlier full-native color; final/UI/player composition is not their first occurrence.'
    report['limitation']='Isolated frames do not establish the cause of temporal fluctuation. Earlier full-native comparison is a different live time; not a same-state quality score.'
    (out/'marked-triangles.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


if __name__=='__main__':main()
