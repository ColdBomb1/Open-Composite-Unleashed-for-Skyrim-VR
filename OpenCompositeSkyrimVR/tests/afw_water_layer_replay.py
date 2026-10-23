"""Offline water-depth controls over saved inputs; never deploys or certifies quality.

Use after a V286 capture to compare the existing surface depth with deliberately
all-opaque and halfway controls on water-covered source pixels. These controls
are experiments, not production refraction models or candidates for deployment.
"""
import copy
import json
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

from verify_afw_compact_boundaries import INPUT, sha


def hybrid_depth(surface, opaque, mask, weight):
    if surface.shape!=opaque.shape or surface.shape!=mask.shape or not 0<=weight<=1:
        raise ValueError('water depth control')
    a=surface.astype('u4')&0xffffff;b=opaque.astype('u4')&0xffffff
    use=mask&(a<0xffffff)&(b<0xffffff)&(b>a)
    result=surface.copy()
    z=np.rint(a[use].astype('f8')*(1-weight)+b[use].astype('f8')*weight).astype('u4')
    result[use]=(surface[use]&0xff000000)|z
    return result


def replay(base):
    import afw_private_player as fixture
    base=Path(base).resolve();fixture.PRIOR=base
    frames=fixture.inputs()
    read=lambda path:json.loads(path.read_text())
    write=lambda path,value:path.write_text(json.dumps(value,indent=2)+'\n')
    file=lambda path:dict(path=str(path),sha256=sha(path))
    root=base/'water-depth-controls';root.mkdir(exist_ok=True)
    sources=[]
    for f in frames:
        run=Path(f['world']['path']).parent.parent;frame,eye,w,h=f['frame'],f['eye'],f['width'],f['height']
        f['composite']=file(run/'finished-frames'/f'{frame}-eye{eye}-composite.bin')
        f['ui']=file(run/'finished-frames'/f'{frame}-eye{eye}-ui.bin')
        mask=np.fromfile(run/'water-evidence'/f'{frame}-eye{eye}-coverage.bin',dtype='u1').reshape(h,w,4)[:,:,2]>0
        surface=np.fromfile(Path(f['depth']['path']),dtype='<u4').reshape(h,w)
        opaque_path=run/'water-evidence'/f'{frame}-eye{eye}-opaque-depth.bin'
        opaque=np.fromfile(opaque_path,dtype='<u4').reshape(h,w) if opaque_path.is_file() else None
        sources.append((run,mask,surface,opaque))
    result=[];binary=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    for name,weight in (('surface',0.),('halfway',.5),('opaque',1.)):
        if weight and any(x[3] is None for x in sources):continue
        job=dict(programs=read(base/'scene-job.json')['finishedWarpPrograms'],frames=copy.deepcopy(frames))
        for f,(run,mask,surface,opaque) in zip(job['frames'],sources):
            if not weight:continue
            path=root/f"{name}-{f['frame']}-depth.bin"
            hybrid_depth(surface,opaque,mask,weight).tofile(path);f['depth']=file(path)
        path=root/f'{name}.json';write(path,job)
        with (root/f'{name}.txt').open('w') as log:
            subprocess.run([str(binary),'hardware',str(path),str(root/name)],check=True,stdout=log,stderr=subprocess.STDOUT)
        report=read(root/name/'result.json');assert report['passed'] and report['debugWarnings']==0
        stats=[]
        for f,(run,mask,surface,opaque) in zip(frames,sources):
            frame,eye,w,h=f['frame'],1-f['eye'],f['width'],f['height']
            generated=np.fromfile(root/name/f'{frame}-eye{eye}-world.bin',dtype='u1').reshape(h,w,4)
            native=np.fromfile(run/'submission-frames'/f'{frame}-eye{eye}-native.bin',dtype='u1').reshape(h,w,4)
            known=generated[:,:,3]>0
            error=np.abs(generated[:,:,:3].astype('i2')-native[:,:,:3].astype('i2')).max(axis=2)
            stats.append(dict(frame=frame,eye=eye,knownPixels=int(known.sum()),meanErrorOnKnownPixels=float(error[known].mean())))
            Image.fromarray(generated[:,:,:3]).resize((900,900)).save(root/f'{name}-{frame}-preview.png')
            Image.fromarray(np.minimum(error*8,255).astype('u1')).resize((900,900)).save(root/f'{name}-{frame}-error.png')
        result.append(dict(control=name,binarySHA256=sha(binary),jobSHA256=sha(path),frames=stats))
    report=dict(controls=result,diagnosticOnly=True,refractionModel=False,imageQualityCertified=False,
        note='Single-depth controls conflate reflected and transmitted light. Global RGB error alone cannot select a production water model.')
    write(root/'result.json',report);return report


if __name__=='__main__':
    import sys
    print(json.dumps(replay(Path(sys.argv[1])),indent=2))
