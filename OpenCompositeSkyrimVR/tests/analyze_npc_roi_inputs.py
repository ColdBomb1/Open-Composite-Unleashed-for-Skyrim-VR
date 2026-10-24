"""Scene-specific, read-only NPC input checks. Motion support is not semantic ground truth."""
import argparse,json
from pathlib import Path
import numpy as np
from PIL import Image,ImageDraw
from prepare_temporal_motion_probe import load,dilate5
from check_temporal_image_alignment import sample
from validate_native_temporal_capture import validate

def meta(root,f,e):
    return json.loads((root/f'frame-{f:03}'/f'eye-{e}.json').read_text())['dispatch']
def camera_grid(m,z):
    w,h=m['renderSize'];ix,iy,*_=m['captureRegions']['input'];yy,xx=np.mgrid[:z.shape[0],:z.shape[1]]
    return np.stack([(xx+ix+.5)/w*2-1,1-(yy+iy+.5)/h*2,z,np.ones_like(z)])
def transform(m,old):
    shift=np.eye(4);shift[:3,3]=np.array(m['currentOrigin'])-old['currentOrigin']
    return np.array(old['currentVP']).reshape(4,4).T@shift@np.linalg.inv(np.array(m['currentVP']).reshape(4,4).T)
def project(m,old,v):
    w,h=m['renderSize'];ix,iy,*_=m['captureRegions']['input'];t=transform(m,old)@v.reshape(4,-1)
    return ((t[0]/t[3]*.5+.5)*w-.5-ix).reshape(v.shape[1:]),((.5-t[1]/t[3]*.5)*h-.5-iy).reshape(v.shape[1:])
def erode(a,r=1):
    p=np.pad(a,r);return np.logical_and.reduce([p[y:y+a.shape[0],x:x+a.shape[1]] for y in range(2*r+1) for x in range(2*r+1)])
def run(root,out):
    if root.name!='NativeROI-20261024-161246-382026203':raise ValueError('Review scene ROIs before reuse')
    validation=validate(root,allow_roi=True);out.mkdir(exist_ok=True,parents=True);rows=[]
    for e in [0,1]:
      for f in [10,20,31]:
        folder=root/f'frame-{f:03}';m=meta(root,f,e);p=meta(root,f-1,e);w,h=m['renderSize'];z=load(folder/f'eye-{e}-depth.afwtex')[:,:,0]
        raw=load(folder/f'eye-{e}-raw_motion.afwtex').astype('f8');got=load(folder/f'eye-{e}-motion.afwtex').astype('f8');yy,xx=np.mgrid[:z.shape[0],:z.shape[1]]
        v=camera_grid(m,z);cx,cy=project(m,p,v);cam=np.stack([cx-xx,cy-yy],axis=-1);res=raw*[w,h]-cam;mag=np.linalg.norm(res,axis=-1)
        jd=(np.array(p['rasterJitterPixels'])-m['rasterJitterPixels'])/[w,h];native=(raw-jd).astype('<f2');repro=dilate5(z,native).astype('f8');err=np.linalg.norm((got-repro)*[w,h],axis=-1)
        region=(xx>=330)&(xx<510)&(yy>=550)&(yy<650)
        # Selected movement support is a diagnostic subset, not proof of every actor pixel.
        mask=region&(mag>.015);inside=erode(mask);xs=xx[inside].astype(float);ys=yy[inside].astype(float)
        c=load(folder/f'eye-{e}-color.afwtex')[:,:,:3].astype('f4');target=c.mean(-1)[inside];nx=xs.copy();ny=ys.copy()
        for oldf in range(f,f-8,-1):
            mv=load(root/f'frame-{oldf:03}'/f'eye-{e}-raw_motion.afwtex').astype('f4')
            dx=sample(mv[:,:,0],nx,ny)*w;dy=sample(mv[:,:,1],nx,ny)*h;nx+=dx;ny+=dy
        cx,cy=project(m,meta(root,f-8,e),v[:,inside]);old=load(root/f'frame-{f-8:03}'/f'eye-{e}-color.afwtex')[:,:,:3].astype('f4').mean(-1)
        cost=lambda x,y:float(np.minimum(np.abs(sample(old,x,y)-target),40).mean())
        scores=[(cost(nx+dx,ny+dy),float(dx),float(dy)) for dy in np.arange(-1,1.01,.25) for dx in np.arange(-1,1.01,.25)]
        rows.append(dict(eye=e,frame=f,movingSamples=int(mask.sum()),interiorSamples=int(inside.sum()),nativeCost8frames=cost(nx,ny),cameraCost8frames=cost(cx,cy),bestExtraOffset=min(scores),dilationErrorMax=float(err[region].max()),rawMinusCameraP50P99Max=np.percentile(mag[region],[50,99,100]).tolist()))
        if f==20:
            # Exact mapping through full-frame coordinates and raster jitter.
            ox,oy,*_=m['captureRegions']['output'];ix,iy,*_=m['captureRegions']['input'];ow,oh=m['outputSize'];Y,X=np.mgrid[960:1090,580:850]
            px=(X+ox+.5)*w/ow-.5+m['rasterJitterPixels'][0]-ix;py=(Y+oy+.5)*h/oh-.5+m['rasterJitterPixels'][1]-iy
            align=np.stack([sample(c[:,:,k],px,py) for k in range(3)],axis=-1)
            output=load(folder/f'eye-{e}-output.afwtex')[960:1090,580:850,:3]
            canvas=Image.new('RGB',(1080,1650));draw=ImageDraw.Draw(canvas)
            for n,(label,a) in enumerate([('DLSS output (4x nearest enlargement)',output),('Current input: bilinear mapped to output grid; lower resolution, not ground truth',align),('Native motion support: red is >=0.15 render px beyond camera motion',None)]):
                if a is None:
                    strength=np.clip(sample(mag,px,py)/.15,0,1);a=np.stack([strength*255,np.zeros_like(strength),255-strength*255],-1)
                canvas.paste(Image.fromarray(np.uint8(np.clip(a,0,255))).resize((1080,520),Image.Resampling.NEAREST),(0,550*n+30));draw.text((8,550*n+8),label,fill='white')
            canvas.save(out/f'npc-input-output-eye{e}.png')
    ms=[meta(root,f,0) for f in range(validation['stereoFrames'])]
    result=dict(validation=validation,deltaTimeMinMedianMax=np.percentile([m['deltaTimeMs'] for m in ms],[0,50,100]).tolist(),checks=rows,
      limitations='Hand-selected scene ROI; motion-defined interior subset, not semantic ground truth. Eight-frame bilinear trajectories can cross occlusions and do not validate all animated pixels. RGB code-value photometric costs, not perceptual scores. ROI cannot reproduce full-frame SDK history.')
    (out/'npc-input-checks.json').write_text(json.dumps(result,indent=2));print(json.dumps(result,indent=2))
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path);a=p.parse_args();run(a.source,a.output)
