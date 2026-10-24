"""Isolate the original DLSS motion algorithm on a NEW-build passive capture.

Not a replay of the original deployment: rendered color/jitter amplitude, timing,
and initial opaque SDK history cannot be restored. Matches dd80f73 with actorMV
on and fsr3LocoInjection off: previous submitted VP, no renderer-origin shift,
generator-sign current jitter in camera reconstruction, native-vector magnitude
heuristic, zero jitter delta, and optional former 5x5 dilation. Use replay variant
legacy-jitter to also restore the original SDK jitter-X convention.
"""
import argparse
import json
from pathlib import Path
import struct
import numpy as np
from prepare_native_temporal_replay import prepare
from prepare_temporal_motion_probe import load, dilate5


def run(source, output):
    source=source.resolve();output.mkdir(parents=True,exist_ok=True)
    prepare(source,output/'reference-jobs.txt')
    reference=(output/'reference-jobs.txt').read_text()
    jobs={'legacy-motion':reference,'legacy-motion-dilate5':reference}
    for mode in jobs:(output/mode).mkdir(exist_ok=True)
    previous=[None,None];stats=[]
    for frame,entry in enumerate(json.loads((source/'sequence_manifest.json').read_text())['frames']):
        folder=source/entry['folder']
        for eye in range(2):
            meta=json.loads((folder/f'eye-{eye}.json').read_text())['dispatch'];w,h=meta['renderSize']
            depth=load(folder/f'eye-{eye}-depth.afwtex')[:,:,0]
            raw=load(folder/f'eye-{eye}-raw_motion.afwtex')
            current=np.array(meta['currentVP']).reshape(4,4).T
            result=np.asarray(raw).copy();native_count=0
            if frame:
                transform=previous[eye] @ np.linalg.inv(current)
                jitter=np.array(meta['jitterPixels'])*[-1,1]/[w,h]
                for start in range(0,h,128):
                    end=min(start+128,h);y,x=np.mgrid[start:end,:w]
                    uv=np.stack([(x+.5)/w-jitter[0],(y+.5)/h-jitter[1]])
                    z=np.asarray(depth[start:end],dtype='f8')
                    v=np.stack([uv[0]*2-1,1-uv[1]*2,z,np.ones_like(z)])
                    t=(transform @ v.reshape(4,-1)).reshape(v.shape)
                    camera=np.moveaxis(np.stack([t[0]/t[3]*.5+.5,.5-t[1]/t[3]*.5])-uv,0,-1)
                    game=np.asarray(raw[start:end],dtype='f8')
                    use=(np.sum(game*game,axis=-1)>1e-10)&(np.sum((game-camera)**2,axis=-1)>np.maximum(1e-10,np.sum(camera*camera,axis=-1)*.0025))
                    native_count+=int(use.sum())
                    result[start:end]=np.where((z<.0001)[:,:,None],0,np.where(use[:,:,None],game,camera)).astype('<f2')
            previous[eye]=current
            stats.append(dict(frame=frame,eye=eye,nativeFraction=native_count/(w*h)))
            for mode,data in {'legacy-motion':result,'legacy-motion-dilate5':dilate5(depth,result)}.items():
                path=(output/mode/f'frame{frame}-eye{eye}.afwtex').resolve()
                with path.open('wb') as f:
                    f.write(struct.pack('<8s7I',b'AFWTEX1\0',1,36,w,h,34,4,w*4));f.write(data.tobytes())
                original=(folder/f'eye-{eye}-motion.afwtex').as_posix()
                jobs[mode]=jobs[mode].replace('"'+original+'"','"'+path.as_posix()+'"')
            print(f'Legacy motion frame {frame} eye {eye}',flush=True)
    for mode,text in jobs.items():(output/f'{mode}-jobs.txt').write_text(text)
    (output/'legacy-motion-statistics.json').write_text(json.dumps(stats,indent=2))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path);parser.add_argument('output',type=Path)
    args=parser.parse_args();run(args.source,args.output)
