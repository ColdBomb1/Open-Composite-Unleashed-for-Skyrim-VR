"""High-resolution-motion experiments on generated NPC data; no game edits."""
import argparse,json,shlex
from pathlib import Path
import numpy as np
from PIL import Image,ImageDraw
import probe_npc_motion_footprint as scene
from prepare_branch_motion_replay import dilate
from prepare_temporal_motion_probe import load

def prepare(root):
    W,H,OW,OH,N=scene.W,scene.H,scene.OW,scene.OH,scene.N
    d=root/'highmv';d.mkdir(exist_ok=True);jobs={k:['OCU_NATIVE_REPLAY 2 1'] for k in ['oracle1','nearest1','nearest2']};Y,X=np.mgrid[:OH,:OW]
    lines=(root/'native-jobs.txt').read_text().splitlines()[1:]
    for f in range(N):
        row=shlex.split(lines[f*2]);jx,jy=map(float,row[10:12]);folder=root/f'frame-{f:03}'
        _,z,s,_=scene.scene(X+.5-jx*OW/W,Y+.5-jy*OH/H,f);motion=np.zeros((OH,OW,2),dtype='<f2');motion[:,:,0]=-s/OW
        oracle=dilate(z.astype('f4'),motion,1)
        ix=np.minimum(((X+.5)*W/OW).astype(int),W-1);iy=np.minimum(((Y+.5)*H/OH).astype(int),H-1)
        lowz=load(folder/'depth.afwtex')[:,:,0];lowmv=load(folder/'native.afwtex');nearest=lowmv[iy,ix];nz=lowz[iy,ix]
        for k,a in [('oracle1',oracle),('nearest1',dilate(nz,nearest,1)),('nearest2',dilate(nz,nearest,2))]:
            file=d/f'{k}-{f:03}.afwtex';scene.save(file,a,34)
            for e in [0,1]:
                r=shlex.split(lines[f*2+e]);r[12:14]=map(str,[OW,OH]);r[18]=file.resolve().as_posix()
                jobs[k].append(' '.join(r[:16])+' '+' '.join('"'+v+'"' for v in r[16:]))
    for k,lines in jobs.items():(d/f'{k}-jobs.txt').write_text('\n'.join(lines)+'\n')
    (d/'provenance.json').write_text(json.dumps(dict(type='synthetic-high-resolution-motion',oracle='Analytic geometry at output grid then radius-1 nearest-depth dilation; information not available in Skyrim',nearest='Nearest mapped render samples, followed by radius-1 or radius-2 output-space nearest-depth dilation; no oracle geometry',motionUnits='per-eye UV; SDK scales to output pixels; MVLowRes flag cleared',colorDepthUnchanged=True),indent=2))

def analyze(root):
    Y,X=np.mgrid[:scene.OH,:scene.OW];f=47;own=scene.scene(X+.5,Y+.5,f)[3];covered=np.zeros_like(own,dtype=bool)
    for ff in range(f+1):covered|=scene.scene(X+.5,Y+.5,ff)[3]!=0
    variants={'native':root/'k-native-crop-frame47-eye0.afwtex'}
    for k in ['oracle1','nearest1','nearest2']:
        p=root/f'highmv/k-{k}-crop-frame47-eye0.afwtex'
        if p.exists():variants[k]=p
    truth=load(root/'frame-047/truth.afwtex')[:,:,0].astype('f4');results=[]
    for i in range(3):
        fy,fx=np.nonzero(own==i+1);area=(np.abs(X-(130+190*i+f*.35*(i+1)))<7*(i+1)+20)&(np.abs(Y-190)<18*(i+1)+20)&~covered;py,px=np.nonzero(area);dist=np.full(px.shape,np.inf)
        for yy,xx in zip(fy,fx):dist=np.minimum(dist,np.hypot(px-xx,py-yy))
        for key,path in variants.items():
            output=load(path)[:,:,0].astype('f4');err=np.abs(output[py,px]-truth[py,px]);inside=own==i+1
            results.append(dict(figure=i,variant=key,neverCoveredBackgroundMAE=[float(err[(dist>lo)&(dist<=hi)].mean()) for lo,hi in [(0,2),(2,4),(4,8),(8,16)]],foregroundMAE=float(np.abs(output-truth)[inside].mean()),globalMAE=float(np.abs(output-truth).mean())))
    (root/'highmv/results.json').write_text(json.dumps(results,indent=2));print(json.dumps(results,indent=2))
    canvas=Image.new('RGB',(420*len(variants),400),(25,25,25));draw=ImageDraw.Draw(canvas)
    for j,(label,path) in enumerate(variants.items()):
        im=Image.fromarray(np.asarray(load(path)[:,:,:3])).crop((110,160,180,220)).resize((420,360),Image.Resampling.NEAREST);canvas.paste(im,(420*j,30));draw.text((420*j+6,8),label,fill='white')
    canvas.save(root/'highmv/comparison.png')
    candidates=[('Analytic reference',root/'frame-047/truth.afwtex'),
                ('Current 5x5 render-resolution MV',root/'k-dilate5-crop-frame47-eye0.afwtex'),
                ('Tight output-resolution MV',root/'highmv/k-nearest1-crop-frame47-eye0.afwtex'),
                ('Intermediate output-resolution MV',root/'highmv/k-disk2-crop-frame47-eye0.afwtex')]
    canvas=Image.new('RGB',(1680,400),(25,25,25));draw=ImageDraw.Draw(canvas)
    for j,(label,path) in enumerate(candidates):
        im=Image.fromarray(np.asarray(load(path)[:,:,:3])).crop((110,160,180,220)).resize((420,360),Image.Resampling.NEAREST)
        canvas.paste(im,(420*j,30));draw.text((420*j+6,8),label,fill='white')
    canvas.save(root/'highmv/candidate-comparison.png')

def sequence(root, candidates=None, destination=None):
    """Score settled history across a complete jitter cycle, not a selected frame.

    Background temporal error measures frame-to-frame error change at fixed pixels
    that were never covered by an actor. Foreground errors include coverage edges;
    a separate interior excludes the nearest two output pixels at each boundary.
    """
    Y,X=np.mgrid[:scene.OH,:scene.OW]
    covered=np.zeros(X.shape,dtype=bool)
    variants={k:root/f'k-{k}' for k in ['native','dilate5']}
    variants.update({k:root/f'highmv/k-{k}' for k in ['oracle1','nearest1','nearest2','lowradius1','disk2']})
    if candidates:
        variants.update(candidates)
    destination = destination or root/'highmv'
    destination.mkdir(parents=True, exist_ok=True)
    variants={k:p for k,p in variants.items() if Path(str(p)+'-crop-frame47-eye0.afwtex').exists()}
    accum={};previous={};previous_truth=None
    def record(key,values):
        total,n=accum.get(key,(0.,0));accum[key]=(total+float(values.sum()),n+values.size)
    for f in range(scene.N):
        own=scene.scene(X+.5,Y+.5,f)[3];covered|=own!=0
        truth=load(root/f'frame-{f:03}/truth.afwtex')[:,:,0].astype('f4')
        outputs={k:load(Path(str(p)+f'-crop-frame{f}-eye0.afwtex'))[:,:,0].astype('f4') for k,p in variants.items()}
        if f>=24:
            for i in range(3):
                fg=own==i+1;fy,fx=np.nonzero(fg)
                area=(np.abs(X-(130+190*i+f*.35*(i+1)))<7*(i+1)+20)&(np.abs(Y-190)<18*(i+1)+20)&~covered
                py,px=np.nonzero(area);dist=np.full(px.shape,np.inf)
                for yy,xx in zip(fy,fx):dist=np.minimum(dist,np.hypot(px-xx,py-yy))
                interior=fg.copy()
                for dy in range(-2,3):
                    for dx in range(-2,3):interior&=np.roll(fg,(dy,dx),(0,1))
                for k,output in outputs.items():
                    error=output-truth
                    record((k,i,'foreground'),np.abs(error[fg]))
                    record((k,i,'interior'),np.abs(error[interior]))
                    for lo,hi in [(0,2),(2,4),(4,8),(8,16)]:
                        mask=(dist>lo)&(dist<=hi)
                        record((k,i,f'background-{lo}-{hi}'),np.abs(error[py,px][mask]))
                        temporal=np.abs(error-(previous[k]-previous_truth))
                        record((k,i,f'background-temporal-{lo}-{hi}'),temporal[py,px][mask])
        previous=outputs;previous_truth=truth
    rows=[dict(variant=k,figure=i,metric=m,samples=n,mean=total/n) for (k,i,m),(total,n) in accum.items()]
    (destination/'sequence-results.json').write_text(json.dumps(rows,indent=2))
    for i in range(3):
        print('Figure',i)
        for k in variants:
            values={r['metric']:round(r['mean'],3) for r in rows if r['variant']==k and r['figure']==i}
            print(k,values)
    low=load(root/'k-static-crop-frame47-eye0.afwtex')
    high=load(root/'highmv/k-static-crop-frame47-eye0.afwtex')
    (destination/'stationary-control.json').write_text(json.dumps(dict(
        lowHighMotionOutputsByteIdentical=bool(np.array_equal(low,high)),
        maxDifference=int(np.abs(low.astype('i2')-high.astype('i2')).max())),indent=2))

def controls(root):
    """Low-resolution radius one and matched stationary high-MV control."""
    d=root/'highmv'
    for mode,source in [('lowradius1',root/'native-jobs.txt'),('static',root/'static/jobs.txt')]:
        lines=source.read_text().splitlines();jobs=[lines[0]]
        for line in lines[1:]:
            row=shlex.split(line);f,e=map(int,row[:2]);w,h,ow,oh=map(int,row[2:6])
            file=d/f'{mode}-{f:03}.afwtex'
            if e==0:
                if mode=='static':a=np.zeros((oh,ow,2),dtype='<f2')
                else:a=dilate(load(Path(row[17]))[:,:,0],load(Path(row[18])),1)
                scene.save(file,a,34)
            if mode=='static':row[12:14]=map(str,[ow,oh])
            row[18]=file.resolve().as_posix()
            jobs.append(' '.join(row[:16])+' '+' '.join('"'+v+'"' for v in row[16:]))
        (d/f'{mode}-jobs.txt').write_text('\n'.join(jobs)+'\n')

def disk(root):
    """A 13-sample output-space kernel between 3x3 and 5x5 square dilation."""
    d=root/'highmv';lines=(root/'native-jobs.txt').read_text().splitlines();jobs=[lines[0]]
    iy=np.minimum(((np.arange(scene.OH)+.5)*scene.H/scene.OH).astype(int),scene.H-1)
    ix=np.minimum(((np.arange(scene.OW)+.5)*scene.W/scene.OW).astype(int),scene.W-1)
    for f in range(scene.N):
        folder=root/f'frame-{f:03}';z=load(folder/'depth.afwtex')[:,:,0][iy[:,None],ix[None,:]]
        mv=load(folder/'native.afwtex')[iy[:,None],ix[None,:]];result=mv.copy();best=np.ones_like(z)
        for dy in range(-2,3):
            for dx in range(-2,3):
                if dx*dx+dy*dy>4:continue
                y=np.clip(np.arange(scene.OH)+dy,0,scene.OH-1)[:,None]
                x=np.clip(np.arange(scene.OW)+dx,0,scene.OW-1)[None,:]
                neighbor=z[y,x];use=neighbor<best
                np.copyto(best,neighbor,where=use);np.copyto(result,mv[y,x],where=use[:,:,None])
        path=d/f'disk2-{f:03}.afwtex';scene.save(path,result,34)
        for e in [0,1]:
            row=shlex.split(lines[1+f*2+e]);row[12:14]=map(str,[scene.OW,scene.OH]);row[18]=path.resolve().as_posix()
            jobs.append(' '.join(row[:16])+' '+' '.join('"'+v+'"' for v in row[16:]))
    (d/'disk2-jobs.txt').write_text('\n'.join(jobs)+'\n')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('mode',choices=['prepare','analyze','sequence','controls','disk']);p.add_argument('directory',type=Path);a=p.parse_args();globals()[a.mode](a.directory)
