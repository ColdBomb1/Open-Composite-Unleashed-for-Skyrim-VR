"""Synthetic moving silhouettes with exact per-surface motion; NOT captured Skyrim.
Uses the existing GPU replay transport with generated full-frame inputs and 4x4
analytic reference. Identical eye inputs are a harness constraint, not a VR test.
"""
import argparse,json,struct
from pathlib import Path
import numpy as np
from PIL import Image,ImageDraw
from prepare_temporal_motion_probe import load,dilate5
W,H,OW,OH,N=372,209,640,360,48

def halton(n,b):
    f=1.;r=0.
    while n:f/=b;r+=f*(n%b);n//=b
    return r-.5

def scene(x,y,frame):
    bg=125+30*np.sin(.8*x+.22*y)+22*np.cos(.45*y-.2*x)+12*np.sin(1.4*x)*np.sin(1.2*y)
    val=bg.copy();depth=np.full_like(bg,1.,dtype=float);speed=np.zeros_like(bg);owner=np.zeros(bg.shape,dtype='u1')
    for i,scale in enumerate([1.,2.,3.]):
        s=.35*scale;lx=(x-(130+190*i+frame*s))/scale;ly=(y-190)/scale
        body=((ly>=-10)&(ly<6)&(np.abs(lx)<(5.0+.1*ly)))
        head=(lx*lx+(ly+14)**2<3.5**2)
        legs=(ly>=6)&(ly<17)&(np.abs(lx)>1)&(np.abs(lx)<4.5)
        arms=(ly>=-8)&(ly<7)&(np.abs(lx)>5)&(np.abs(lx)<7)
        fg=body|head|legs|arms
        val=np.where(fg,55+14*np.sin(lx*.9)+8*np.cos(ly*.5),val)
        z=3000/scale;hardware=350000/(350000-13)-350000*13/((350000-13)*z)
        depth=np.where(fg,hardware,depth);speed=np.where(fg,s,speed);owner=np.where(fg,i+1,owner)
    # Background plane, not sky, behind every figure.
    depth=np.where(owner==0,350000/(350000-13)-350000*13/((350000-13)*8000),depth)
    return val,depth,speed,owner

def rgba(v):
    a=np.full((*v.shape,4),255,dtype='u1');a[:,:,:3]=np.rint(np.clip(v,0,255)).astype('u1')[:,:,None];return a

def save(p,a,fmt):
    h,w=a.shape[:2];bpp=4;p.write_bytes(struct.pack('<8s7I',b'AFWTEX1\0',1,36,w,h,fmt,bpp,w*bpp)+a.tobytes())

def prepare(root):
    root.mkdir(exist_ok=True,parents=True);jobs={k:['OCU_NATIVE_REPLAY 2 1'] for k in ['native','dilate5']};phase=int(8*(OW/W)**2+.5)
    yy,xx=np.mgrid[:H,:W];Y,X=np.mgrid[:OH,:OW]
    for f in range(N):
        d=root/f'frame-{f:03}';d.mkdir(exist_ok=True);jx,jy=halton(f%phase+1,2),halton(f%phase+1,3)
        c,z,s,_=scene((xx+.5-jx)*OW/W,(yy+.5-jy)*OH/H,f)
        mv=np.zeros((H,W,2),dtype='<f2');mv[:,:,0]=-s/OW
        save(d/'color.afwtex',rgba(c),28);save(d/'depth.afwtex',z.astype('<f4'),41);save(d/'native.afwtex',mv,34);save(d/'dilate5.afwtex',dilate5(z.astype('f4'),mv),34)
        truth=np.zeros((OH,OW))
        for sy in range(4):
          for sx in range(4):truth+=scene(X+(sx+.5)/4,Y+(sy+.5)/4,f)[0]/16
        save(d/'truth.afwtex',rgba(truth),28)
        for key,lines in jobs.items():
          for e in [0,1]:
            values=[f,e,W,H,OW,OH,13,350000,1.7,16,jx,jy,W,H,int(f==0),0]
            paths=[d/'color.afwtex',d/'depth.afwtex',d/f'{key}.afwtex',d/'native.afwtex',d/'truth.afwtex']
            lines.append(' '.join(map(str,values))+' '+' '.join('"'+p.resolve().as_posix()+'"' for p in paths))
    for k,lines in jobs.items():(root/f'{k}-jobs.txt').write_text('\n'.join(lines)+'\n')
    (root/'synthetic-provenance.json').write_text(json.dumps(dict(type='analytic-moving-silhouettes',frames=N,render=[W,H],output=[OW,OH],jitter='Halton 2,3; raster samples subtract supplied jitter',motion='exact current-to-previous UV displacement per visible surface',groundTruth='4x4 analytic integration',noSkyrimCaptureUsed=True,limitations=__doc__),indent=2))
    print('Prepared synthetic full-frame jobs, not a native capture')

def prepare_static(root):
    """Freeze geometry at moving frame 47; final color/depth must match exactly."""
    d=root/'static';d.mkdir(exist_ok=True);yy,xx=np.mgrid[:H,:W];phase=int(8*(OW/W)**2+.5);lines=['OCU_NATIVE_REPLAY 2 1']
    for f in range(N):
        jx,jy=halton(f%phase+1,2),halton(f%phase+1,3)
        c,z,_,_=scene((xx+.5-jx)*OW/W,(yy+.5-jy)*OH/H,N-1)
        save(d/f'color-{f}.afwtex',rgba(c),28);save(d/f'depth-{f}.afwtex',z.astype('<f4'),41)
        if f==0:save(d/'zero-motion.afwtex',np.zeros((H,W,2),dtype='<f2'),34)
        for e in [0,1]:
            values=[f,e,W,H,OW,OH,13,350000,1.7,16,jx,jy,W,H,int(f==0),0]
            paths=[d/f'color-{f}.afwtex',d/f'depth-{f}.afwtex',d/'zero-motion.afwtex',d/'zero-motion.afwtex',root/'frame-047/truth.afwtex']
            lines.append(' '.join(map(str,values))+' '+' '.join('"'+p.resolve().as_posix()+'"' for p in paths))
    (d/'jobs.txt').write_text('\n'.join(lines)+'\n')
    (d/'provenance.json').write_text(json.dumps(dict(type='analytic-stationary-control',sceneFrozenAtFrame=47,frames=N,motion='zero',currentFinalColorAndDepthMatchMovingFinal=True),indent=2))
    for kind in ['color','depth']:
        assert (root/f'frame-047/{kind}.afwtex').read_bytes()==(d/f'{kind}-47.afwtex').read_bytes()

def stationary_comparison(root,ever):
    Y,X=np.mgrid[:OH,:OW];own=scene(X+.5,Y+.5,47)[3];truth=load(root/'frame-047/truth.afwtex')[:,:,0].astype('f4');results=[]
    for i in range(3):
        fy,fx=np.nonzero(own==i+1);area=(np.abs(X-(130+190*i+47*.35*(i+1)))<7*(i+1)+20)&(np.abs(Y-190)<18*(i+1)+20)&~ever
        py,px=np.nonzero(area);dist=np.full(px.shape,np.inf)
        for yy,xx in zip(fy,fx):dist=np.minimum(dist,np.hypot(px-xx,py-yy))
        for variant in ['native','static']:
            o=load(root/f'k-{variant}-crop-frame47-eye0.afwtex')[:,:,0].astype('f4');err=np.abs(o[py,px]-truth[py,px])
            results.append(dict(figure=i,variant=variant,neverCoveredBackgroundMAE=[float(err[(dist>lo)&(dist<=hi)].mean()) for lo,hi in [(0,2),(2,4),(4,8),(8,16)]]))
    (root/'moving-vs-static.json').write_text(json.dumps(results,indent=2))
    a=Image.new('RGB',(1260,400),(25,25,25));d=ImageDraw.Draw(a)
    for j,(label,path) in enumerate([('Analytic reference',root/'frame-047/truth.afwtex'),('Moving: K, exact motion, no custom dilation',root/'k-native-crop-frame47-eye0.afwtex'),('Stationary: K, same final color/depth',root/'k-static-crop-frame47-eye0.afwtex')]):
        im=Image.fromarray(np.asarray(load(path)[:,:,:3])).crop((110,160,180,220)).resize((420,360),Image.Resampling.NEAREST)
        a.paste(im,(420*j,30));d.text((420*j+6,8),label,fill='white')
    a.save(root/'moving-vs-static.png')

def analyze(root):
    Y,X=np.mgrid[:OH,:OW];rows=[];covered=np.zeros((OH,OW),dtype=bool);ever=[]
    for f in range(N):
        covered |= scene(X+.5,Y+.5,f)[3]!=0;ever.append(covered.copy())
    for variant in ['native','dilate5']:
      values={}
      for f in range(24,N):
        truth=load(root/f'frame-{f:03}'/'truth.afwtex')[:,:,0].astype('f4');output=load(root/f'k-{variant}-crop-frame{f}-eye0.afwtex')[:,:,0].astype('f4');own=scene(X+.5,Y+.5,f)[3];old=scene(X+.5,Y+.5,f-1)[3]
        for i in range(3):
            fg=own==i+1;fy,fx=np.nonzero(fg);cx=130+190*i+f*.35*(i+1)
            # Euclidean distance from exact point-sampled foreground, in bounded local box.
            area=(np.abs(X-cx)<7*(i+1)+20)&(np.abs(Y-190)<18*(i+1)+20)&(own==0)&(old==0)
            py,px=np.nonzero(area);dist=np.full(px.shape,np.inf)
            for yy,xx in zip(fy,fx):dist=np.minimum(dist,np.hypot(px-xx,py-yy))
            err=np.abs(output[py,px]-truth[py,px]);
            for lo,hi in [(0,2),(2,4),(4,8),(8,16)]:
                mask=(dist>lo)&(dist<=hi);key=(i,lo,hi)
                acc=values.setdefault(key,[0.,0,0.,0]);acc[0]+=float(err[mask].sum());acc[1]+=int(mask.sum())
                untouched=mask&~ever[f][py,px];acc[2]+=float(err[untouched].sum());acc[3]+=int(untouched.sum())
      for (i,lo,hi),(total,n,clean,cn) in values.items():rows.append(dict(variant=variant,figure=i,heightOutputPixels=34*(i+1),backgroundDistance=[lo,hi],samples=n,meanAbsoluteError=total/n,neverCoveredSamples=cn,neverCoveredMAE=clean/cn))
    if (root/'k-direct-crop-frame47-eye1.afwtex').exists():
        different=[[f,e] for f in range(N) for e in [0,1] if (root/f'k-native-crop-frame{f}-eye{e}.afwtex').read_bytes()!=(root/f'k-direct-crop-frame{f}-eye{e}.afwtex').read_bytes()]
        (root/'direct-comparison.json').write_text(json.dumps(dict(comparedEyeOutputs=N*2,differentEyeOutputs=different),indent=2))
    (root/'synthetic-results.json').write_text(json.dumps(rows,indent=2));print(json.dumps(rows,indent=2))
    canvas=Image.new('RGB',(1280,3*380),(20,20,20));draw=ImageDraw.Draw(canvas)
    for row,(label,p) in enumerate([('Analytic 4x4 reference',root/'frame-047/truth.afwtex'),('K: exact surface motion, no custom dilation',root/'k-native-crop-frame47-eye0.afwtex'),('K: same inputs plus custom 5x5 motion dilation',root/'k-dilate5-crop-frame47-eye0.afwtex')]):
        a=load(p)[:,:,:3];im=Image.fromarray(np.asarray(a)).crop((60,125,640,260)).resize((1160,270),Image.Resampling.NEAREST);canvas.paste(im,(10,row*380+30));draw.text((10,row*380+5),label,fill='white')
    canvas.save(root/'synthetic-comparison.png')
    if (root/'k-static-crop-frame47-eye0.afwtex').exists():stationary_comparison(root,ever[-1])
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('mode',choices=['prepare','prepare-static','analyze']);p.add_argument('directory',type=Path);a=p.parse_args();{'prepare':prepare,'prepare-static':prepare_static,'analyze':analyze}[a.mode](a.directory)
