"""GPU/offline qualification of a source-only shallow-water detail correction."""
import json
from pathlib import Path
import subprocess
import numpy as np
from PIL import Image
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v287-water-detail'
PRIOR=BASE.parent/'v286-water-refraction-evidence'
SHADER=ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/water-detail.hlsl'
BINARY=INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'


def read(p):return json.loads(p.read_text())
def write(p,value):p.write_text(json.dumps(value,indent=2)+'\n')
def file(p):return dict(path=str(p),sha256=sha(p))
def invoke(args,log):
    with log.open('w') as f:subprocess.run(list(map(str,args)),check=True,stdout=f,stderr=subprocess.STDOUT)


def inputs():
    frames=[]
    for run in (PRIOR/'runtime').iterdir():
        if not run.is_dir() or not (run/'compact-scene.jsonl').is_file():continue
        rows=[json.loads(s) for s in (run/'compact-scene.jsonl').open()]
        warps={r['frame']:r for r in rows if r.get('event')=='finished_frame_warp'}
        for r in rows:
            if r.get('event')!='finished_water_evidence_files':continue
            f,e=r['frame'],r['eye'];warp=warps[f];p=warp['parameters'];transform=np.array(p['transform']).reshape(4,4)
            entry=dict(frame=f,eye=e,width=r['width'],height=r['height'],**p,inverse=np.linalg.inv(transform).flatten().tolist())
            for name,folder,plane,eye in [('depth','finished-frames','depth',e),('world','finished-frames','world',e),
                ('mask','water-evidence','coverage',e),('opaque','water-evidence','opaque-depth',e)]:
                entry[name]=file(run/folder/f'{f}-eye{eye}-{plane}.bin')
            for name,plane in [('warped','world'),('warpedDepth','depth')]:
                entry[name]=file(PRIOR/'water-depth-controls/surface'/f'{f}-eye{1-e}-{plane}.bin')
            entry['native']=file(run/'submission-frames'/f'{f}-eye{1-e}-native.bin');frames.append(entry)
    assert len(frames)==2;return frames


def statistics(frame,output,folder,fog_end):
    f,w,h=frame['frame'],frame['width'],frame['height']
    rgba=lambda p:np.fromfile(p,dtype='u1').reshape(h,w,4)
    before=rgba(frame['warped']['path']);after=rgba(output);native=rgba(frame['native']['path'])
    changed=(after!=before).any(2);assert np.array_equal(after[:,:,3],before[:,:,3])
    assert not changed[before[:,:,3]<255].any()
    raw=np.fromfile(frame['warpedDepth']['path'],dtype='<f4').reshape(h,w)
    y,x=np.where((before[:,:,3]==255)&(raw<1));uv=np.column_stack(((x+.5)/w,(y+.5)/h))
    n,f=frame['nearZ'],frame['farZ'];z=n*f/(f-raw[y,x].astype('f8')*(f-n));t=np.asarray(frame['target']);s=np.asarray(frame['source'])
    ray=uv*(t[[1,3]]-t[[0,2]])+t[[0,2]];points=np.column_stack((ray*z[:,None],-z,np.ones(len(x))))@np.asarray(frame['inverse']).reshape(4,4).T
    source=(points[:,:2]/-points[:,2:3]-s[[0,2]])/(s[[1,3]]-s[[0,2]])
    xy=(source*[w,h]).astype('i4');inside=(xy[:,0]>=0)&(xy[:,0]<w)&(xy[:,1]>=0)&(xy[:,1]<h)
    y,x,xy,source=y[inside],x[inside],xy[inside],source[inside];sx,sy=xy.T
    mask=rgba(frame['mask']['path'])[:,:,2]>0;water=mask[sy,sx]
    target_mask=np.zeros((h,w),bool);target_mask[y[water],x[water]]=True
    assert not changed[~target_mask].any(),'water detail changed non-water pixels'
    depth=lambda p:(np.fromfile(p,dtype='<u4').reshape(h,w)&0xffffff)/16777215.
    d=depth(frame['depth']['path'])[sy,sx];o=depth(frame['opaque']['path'])[sy,sx]
    path=np.maximum(n*f/(f-o*(f-n))-n*f/(f-d*(f-n)),0)*np.sqrt(((source*(s[[1,3]]-s[[0,2]])+s[[0,2]])**2).sum(1)+1)
    error0=np.abs(before[y,x,:3].astype('i2')-native[y,x,:3].astype('i2')).max(1)
    error1=np.abs(after[y,x,:3].astype('i2')-native[y,x,:3].astype('i2')).max(1)
    result=dict(frame=frame['frame'],changedPixels=int(changed.sum()),nonWaterChanged=0,alphaUnchanged=True,groups={})
    for name,m in [('all_water',water),('nearshore',water&(path<128)),('deep',water&(path>=fog_end+2))]:
        result['groups'][name]=dict(pixels=int(m.sum()),beforeMeanMaxRGB=float(error0[m].mean()),afterMeanMaxRGB=float(error1[m].mean()),changed=int(changed[y[m],x[m]].sum()))
    assert result['groups']['deep']['changed']==0
    assert result['groups']['nearshore']['pixels']>10000
    assert result['groups']['nearshore']['afterMeanMaxRGB']<result['groups']['nearshore']['beforeMeanMaxRGB']*.96
    Image.fromarray(after[:,:,:3]).resize((1000,1000)).save(folder/f"{frame['frame']}-preview.png")
    Image.fromarray((changed*255).astype('u1')).resize((1000,1000)).save(folder/f"{frame['frame']}-changed.png")
    return result


def tests():
    BASE.mkdir(exist_ok=True);job=BASE/'water-compile.json';write(job,dict(compileSource=str(SHADER)))
    invoke([BINARY,'hardware',job,BASE/'water-shaders'],BASE/'water-compile.txt');program=read(BASE/'water-shaders/program.json')
    proofs=[];synthetic=BASE/'water-synthetic.json';write(synthetic,dict(program=program))
    for device in ('hardware','warp'):
        folder=BASE/f'water-{device}';invoke([BINARY,device,synthetic,folder],BASE/f'water-{device}.txt')
        r=read(folder/'result.json');assert r['passed'] and r['debugWarnings']==0;proofs.append(file(folder/'result.json'))
    frames=inputs();results=[]
    for end in (128,256,512):
        folder=BASE/f'water-captured-{end}';job=BASE/f'water-captured-{end}.json';write(job,dict(program=program,frames=frames,fogEnd=end,fogRange=end,fogPower=1,refractionScale=.75,radius=3))
        invoke([BINARY,'hardware',job,folder],BASE/f'water-captured-{end}.txt');r=read(folder/'result.json');assert r['passed'] and r['debugWarnings']==0
        result=[statistics(f,folder/f"{f['frame']}-color.bin",folder,end) for f in frames]
        results.append(dict(fogEnd=end,frames=result,timing=r['frames']));proofs.append(file(folder/'result.json'))
    write(BASE/'water-detail-proof.json',dict(passed=True,binary=file(BINARY),shader=file(SHADER),program=program,reports=proofs,results=results,
        qualityCertified=False,originalDepthUnchanged=True,additionalNativeDraws=0))
    print(json.dumps(results,indent=2))


if __name__=='__main__':tests()
