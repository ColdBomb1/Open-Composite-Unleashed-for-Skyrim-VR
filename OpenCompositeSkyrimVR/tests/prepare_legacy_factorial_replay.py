"""Separate SDK jitter from motion preprocessing on an actual legacy capture.

All jobs keep color/depth/resolution/timing/resets fixed. The legacy baseline uses
captured processed motion and captured SDK jitter. 'raster' changes only SDK jitter
to measured raster displacement. 'native' replaces motion with finite raw vectors
minus measured raster jitter displacement, with camera fallback for nonfinite raw
vectors. Optional 'native5' also restores the former 5x5 dilation. Frame zero keeps
captured motion because preceding raster jitter is unavailable; SDK history resets.
"""
import argparse,json,shlex,struct
from pathlib import Path
import numpy as np
from prepare_native_temporal_replay import prepare
from prepare_temporal_motion_probe import load,camera_motion,dilate5

def run(source,output,with_dilation):
    source=source.resolve();output.mkdir(parents=True,exist_ok=True)
    prepare(source,output/'legacy-jobs.txt',allow_legacy=True)
    lines=(output/'legacy-jobs.txt').read_text().splitlines();header=lines[0]
    modes=['legacy-raster','native-legacy','native-raster']
    if with_dilation:modes+=['native5-legacy','native5-raster']
    jobs={m:[header] for m in modes};previous=[None,None];stats=[]
    for line in lines[1:]:
        v=shlex.split(line)
        if len(v)!=21:raise ValueError('Unexpected replay record layout')
        frame,eye,w,h=map(int,v[:4]);folder=Path(v[16]).parent
        m=json.loads((folder/f'eye-{eye}.json').read_text())['dispatch']
        if not m.get('legacyDlssInputs') or 'rasterJitterPixels' not in m:raise ValueError('Requires explicit legacy/raster metadata')
        depth=load(folder/f'eye-{eye}-depth.afwtex')[:,:,0];raw=load(folder/f'eye-{eye}-raw_motion.afwtex')
        native=np.asarray(load(folder/f'eye-{eye}-motion.afwtex')).copy()
        if frame:
            jitter=(np.array(previous[eye]['rasterJitterPixels'])-m['rasterJitterPixels'])/[w,h]
            native=(np.asarray(raw,dtype='f4')-jitter).astype('<f2')
            invalid=~np.isfinite(raw).all(-1)
            if invalid.any():native[invalid]=camera_motion(m,previous[eye],depth)[invalid]
        previous[eye]=m
        data={'native':native}
        if with_dilation:data['native5']=dilate5(depth,native)
        paths={}
        for kind,a in data.items():
            path=(output/f'{kind}-frame{frame}-eye{eye}.afwtex').resolve();paths[kind]=path.as_posix()
            with path.open('wb') as f:
                f.write(struct.pack('<8s7I',b'AFWTEX1\0',1,36,w,h,34,4,w*4));f.write(a.tobytes())
        for mode in modes:
            n=v.copy();kind,jitter_mode=mode.split('-')
            if kind!='legacy':n[18]=paths[kind]
            if jitter_mode=='raster':n[10:12]=list(map(str,m['rasterJitterPixels']))
            jobs[mode].append(' '.join(n[:16])+' '+' '.join('"'+x+'"' for x in n[16:]))
        legacy=load(folder/f'eye-{eye}-motion.afwtex')
        delta=(legacy[::4,::4].astype('f4')-native[::4,::4])*[w,h]
        stats.append(dict(frame=frame,eye=eye,motionDifferencePixels=np.percentile(np.linalg.norm(delta,axis=-1),[50,95,99]).tolist()))
        print('Prepared factorial',frame,eye,flush=True)
    for mode,rows in jobs.items():(output/f'{mode}-jobs.txt').write_text('\n'.join(rows)+'\n')
    (output/'factorial-motion-statistics.json').write_text(json.dumps(stats,indent=2))

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    p.add_argument('--with-dilation',action='store_true');a=p.parse_args();run(a.source,a.output,a.with_dilation)
