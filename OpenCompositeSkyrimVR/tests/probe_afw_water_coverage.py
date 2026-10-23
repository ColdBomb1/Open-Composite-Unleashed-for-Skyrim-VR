"""Test support on the captured planar water surface, without target color input."""
import json
import numpy as np
from PIL import Image, ImageDraw
from probe_afw_material_correspondence import load, sample
from probe_afw_history_filters import between, project
from analyze_afw_remaining_error import ART, box, LUMA


def main():
    root=ART/'v325-direct-render-benchmark';out=root/'offcenter-review';reports=[]
    for folder in sorted((root/'runtime/captures').glob('*-eye*')):
        r,p=load(folder);d=p('history_depth');wm=p('history_water')[...,2];h,w=d.shape
        yy,xx=np.mgrid[:h:8,:w:8];mask=(wm[::8,::8]>0)&(d[::8,::8]<1)
        A=np.stack([(xx+.5)/w*2-1,1-(yy+.5)/h*2,np.ones_like(xx)],-1)[mask];b=d[::8,::8][mask]
        fit=np.linalg.lstsq(A,b,rcond=None)[0]
        for _ in range(3):
            ok=abs(A@fit-b)<1e-6;fit=np.linalg.lstsq(A[ok],b[ok],rcond=None)[0]
        cameras=r['reconstruction']['camera']['cameras'];target=cameras[r['targetEye']];old=r['historyCamera'];real=cameras[r['realEye']]
        plane=np.linalg.inv(between(old,target)).T@np.array([fit[0],fit[1],-1,fit[2]])
        # Only recorded water neighborhood; planar extrapolation is diagnostic,
        # never permission to fill unknown shoreline/player geometry.
        y0,y1=1000,2250;yy,xx=np.mgrid[y0:y1,:w];uv=np.stack([(xx+.5)/w,(yy+.5)/h],-1)
        depth=-(plane[0]*(uv[...,0]*2-1)+plane[1]*(1-uv[...,1]*2)+plane[3])/plane[2]
        hu,hz=project(uv,depth,between(target,old));cu,cz=project(uv,depth,between(target,real))
        wet=(sample(p('history_water'),hu)[...,2]>1)&(sample(p('source_water'),cu)[...,2]>1)
        wet&=np.all((hu>.03)&(hu<.97)&(cu>.03)&(cu<.97),-1)&(depth>0)&(depth<1)
        wet=box(wet.astype(float),2)>.99999
        wet&=sample(p('history_player'),hu)==0
        wet&=sample(p('source_player'),cu)==0
        world=p('warped_world')[y0:y1];gen=p('generated_final')[y0:y1]
        historical=sample(p('history_color'),hu)[...,:3]
        missing=wet&(world[...,3]==0)
        bad=missing.copy()
        if r['nativeReferenceValid']:
            native=p('native_world_atlas')[y0:y1,r['targetEye']*w:(r['targetEye']+1)*w,:3]
            error=(world[...,:3].astype(float)-native)@LUMA
            bad=wet&(error < -15)
        remaining=set(np.flatnonzero(bad).tolist());blobs=[]
        while remaining:
            seed=remaining.pop();todo=[seed];count=0;loX=w;hiX=0;loY=h;hiY=0
            while todo:
                v=todo.pop();y,x=divmod(v,w);count+=1;loX=min(loX,x);hiX=max(hiX,x);loY=min(loY,y);hiY=max(hiY,y)
                for q in (v-w,v+w,v-1 if x else -1,v+1 if x+1<w else -1):
                    if q in remaining:remaining.remove(q);todo.append(q)
            blobs.append(dict(pixels=count,rect=[loX,loY+y0,hiX-loX+1,hiY-loY+1]))
        blobs=sorted(blobs,key=lambda x:-x['pixels'])[:5]
        report=dict(capture=folder.name,planarSupport=float(ok.mean()),wetPixels=int(wet.sum()),
            missingPixels=int(missing.sum()),darkPixels=int(bad.sum()),blobs=blobs)
        reports.append(report);print(json.dumps(report),flush=True)
        sheet=Image.new('RGB',(384*3,420*min(3,len(blobs))),'#191919');draw=ImageDraw.Draw(sheet)
        for row,blob in enumerate(blobs[:3]):
            x,y,_,_=blob['rect'];x=max(0,min(w-384,x-170));y=max(y0,min(y1-384,y-170));s=(slice(y-y0,y-y0+384),slice(x,x+384))
            for col,(name,a) in enumerate([('Generated final',gen[...,:3]),('Warp before filling',world[...,:3]),('Raw historical lookup',historical)]):
                draw.text((col*384+5,row*420+6),f'{name} {x},{y}',fill='white');sheet.paste(Image.fromarray(np.uint8(a[s])),(col*384,row*420+30))
        if blobs:sheet.save(out/f'{folder.name}-coverage.png')
    (out/'coverage.json').write_text(json.dumps(dict(captures=reports,nativeTargetScoreOnly=True),indent=2)+'\n')

if __name__=='__main__':main()
