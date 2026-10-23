"""CPU-only native-reference diagnosis of missing world pixels, never a GPU input."""
import argparse
import json
from pathlib import Path
import numpy as np
from audit_afw_source_canvas_capture import texture


def clip_transform(a,b):
    av=np.array(a['rendererVP']).reshape(4,4,order='F')
    bv=np.array(b['rendererVP']).reshape(4,4,order='F')
    shift=np.eye(4);shift[:3,3]=np.array(a['rendererPosAdjust'])-b['rendererPosAdjust']
    return bv@shift@np.linalg.inv(av)


def analyze(inputs,replay,output):
    output.mkdir(parents=True,exist_ok=False);rows=[]
    for r in json.loads((inputs/'manifest.json').read_text())['cases']:
        name=r['name'];gpu=inputs/'gpu-inputs'/name;ref=inputs/'cpu-reference'/name
        target=r['targetMetadata'];sw,sh=target['sourceWidth'],target['sourceHeight']
        x,y,w,h=target['crop']
        color=texture(replay/name/'finished-color.afw',(28,))
        mask=texture(ref/'target-player-mask.afw',(62,))[:,:,0]>0
        depth=texture(ref/'target-depth.afw',(41,))[:,:,0]
        yy,xx=np.where((color[:,:,3]==0)&~mask)
        clip=np.stack(((xx+x+.5)/sw*2-1,1-(yy+y+.5)/sh*2,depth[yy,xx],np.ones(len(xx))),axis=1)
        row=dict(name=name,unknownWorldPixels=len(xx));supported=[]
        for label,metadata in [('source',r['sourceMetadata']),('history',r['historyMetadata'])]:
            q=clip@clip_transform(target,metadata).T
            ndc=q[:,:3]/q[:,3:4];uv=ndc[:,:2]*[.5,-.5]+.5
            pixel=uv*[sw,sh]-.5;base=np.floor(pixel).astype(int);f=pixel-base
            z=texture(gpu/f'{label}-depth.afw',(41,))[:,:,0]
            mask_path=gpu/f'{label}-player-mask.afw'
            owner=texture(mask_path,(62,))[:,:,0] if mask_path.exists() else np.zeros_like(z)
            if label=='history':
                mv=texture(gpu/'history-motion.afw',(34,)).astype('f4')
                cm=texture(replay/name/'source-camera-motion.afw',(34,)).astype('f4')
                residual=(mv-cm)*[sw,sh];movement=cm*[sw,sh]
                static=(residual**2).sum(2)<=np.maximum(.25,.0025*(movement**2).sum(2))
            else:static=np.ones_like(z,dtype=bool)
            same=np.zeros(len(xx));valid=np.zeros(len(xx));unmasked=np.zeros(len(xx));motion_valid=np.zeros(len(xx))
            border=int(np.ceil(min(sw,sh)*.02))
            for dy in (0,1):
                for dx in (0,1):
                    px,py=(base+[dx,dy]).T
                    inside=(px>=border)&(py>=border)&(px<sw-border)&(py<sh-border)&(q[:,3]>0)
                    px=px.clip(0,sw-1);py=py.clip(0,sh-1)
                    weights=np.where(dx,f[:,0],1-f[:,0])*np.where(dy,f[:,1],1-f[:,1])
                    match=inside&(abs(z[py,px]-ndc[:,2])<=2.384e-7+.01*np.maximum(1-ndc[:,2],0))
                    same+=weights*match;valid+=weights*inside
                    unmasked+=weights*(match&(owner[py,px]==0))
                    motion_valid+=weights*(match&(owner[py,px]==0)&static[py,px])
            row[label]=dict(inGuardedCanvas=int((valid>=.5).sum()),depthSupported=int((same>=.5).sum()),
                            unmaskedSupported=int((unmasked>=.5).sum()),staticSupported=int((motion_valid>=.5).sum()),
                            weakDepthSupport=int(((same>0)&(same<.5)).sum()))
            supported.append(motion_valid>=.5)
        row['currentOrStaticHistorySupported']=int(np.logical_or(*supported).sum());rows.append(row)
    (output/'diagnosis.json').write_text(json.dumps(dict(rows=rows,nativeReferenceCPUOnly=True),indent=2)+'\n')
    print(json.dumps(rows))


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for n in ('inputs','replay','output'):p.add_argument(n,type=Path)
    a=p.parse_args();analyze(a.inputs,a.replay,a.output)
