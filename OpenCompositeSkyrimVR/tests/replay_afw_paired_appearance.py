"""Replay V316 source-only GPU inputs with/without static appearance reuse."""
import json, argparse
import subprocess
from pathlib import Path
import numpy as np
from PIL import Image
from prepare_afw_direct_edges import ART, INPUT, read, write, sha
from prepare_afw_static_appearance import OUT
REFERENCE_VERSION=318
CAPTURE_VERSION=316


def main():
    captures=ART/f'v{CAPTURE_VERSION}-direct-render-benchmark/runtime/captures'
    manifest=read(OUT/'warp-programs.json');reports=[]
    for path in sorted(captures.glob('*/capture.json')):
        record=read(path);folder=path.parent;fs={f['name']:f for f in record['files']}
        destination=OUT/'recorded-appearance'/folder.name;destination.mkdir(parents=True,exist_ok=True)
        def file(path):return dict(path=str(path.resolve()),sha256=sha(path))
        def plane(name):return file(folder/fs[name]['file'])
        w=fs['source_depth']['width'];h=fs['source_depth']['height'];eye=record['realEye'];target=1-eye
        f=fs['native_world_atlas'];atlas=np.memmap(folder/f['file'],np.uint8,'r',shape=(h,2*w,4))
        color=destination/'source-world.bin';atlas[:,eye*w:(eye+1)*w].tofile(color)
        cameras=record['reconstruction']['camera']['cameras'];old=record['historyCamera'];real=cameras[eye];current=cameras[target]
        matrix=lambda a:np.array(a,np.float64).reshape(4,4).T
        def between(a,b):
            shift=np.eye(4);shift[:3,3]=np.array(a['origin'])-b['origin']
            return matrix(b['vp']) @ shift @ np.linalg.inv(matrix(a['vp']))
        def motion(a):return between(a,dict(vp=a['previousVP'],origin=a['previousOrigin']))
        def infinity(a):
            p=matrix(a['vp']) @ np.linalg.inv(matrix(a['view']))
            return float(p[2,2]/p[3,2])
        transform=between(old,current);params=record['reconstruction']['parameters'];water=record['reconstruction']['waterDetail']
        history=dict(color=plane('history_color'),depth=plane('history_depth'),water=plane('history_water'),
            motion=plane('history_motion'),player=plane('history_player'),
            transform=transform.reshape(-1).tolist(),inverse=np.linalg.inv(transform).reshape(-1).tolist(),
            cameraMotion=[*motion(old).reshape(-1),infinity(old),0,0,0],confidence=water['historyConfidence'],
            sourceInfinity=infinity(real),targetInfinity=infinity(current),historyInfinity=infinity(old),
            appearance=dict(motion=plane('source_motion'),player=plane('source_player'),cameraMotion=motion(real).reshape(-1).tolist()))
        if 'waterHistoryPrimary' in manifest:
            previousReal=dict(vp=real['previousVP'],origin=real['previousOrigin'])
            bridge=between(previousReal,old)
            history['appearance'].update(mode=2,previousSourceToHistory=bridge.reshape(-1).tolist(),historyToPreviousSource=np.linalg.inv(bridge).reshape(-1).tolist())
        if 'materialMotion' in manifest:
            history['materialTransform']=between(old,real).reshape(-1).tolist()
            reference=read(ART/f'v{REFERENCE_VERSION}-direct-render-benchmark/warp-programs.json')
            history['referenceHistoryGather']=reference['historyPrimaryWorld'][1]
            if 'materialMotion' in reference:
                history['referenceMaterialMotion']=reference['materialMotion']
        if (OUT/'preparation.json').exists() and read(OUT/'preparation.json').get('changedStage')=='history gather color only':
            history['referenceHistoryGather']=read(ART/'v318-direct-render-benchmark/warp-programs.json')['historyPrimaryWorld'][1]
        t=np.array(params['transform']).reshape(4,4)
        frame=dict(frame=record['frame'],eye=eye,width=w,height=h,depth=plane('source_depth'),world=file(color),
            mask=plane('source_water'),opaque=plane('source_opaque'),transform=params['transform'],inverse=np.linalg.inv(t).reshape(-1).tolist(),
            source=params['source'],target=params['target'],nearZ=params['nearZ'],farZ=params['farZ'],
            optics=[water['cutoffGameUnits'],water['rangeGameUnits'],water['power']],history=history)
        job=dict(program=manifest.get('waterHistoryPrimary',manifest['waterAppearance']),worldPrograms=manifest,reconstructCurrent=True,frames=[frame])
        write(destination/'job.json',job)
        with (destination/'execution.txt').open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'),'hardware',str(destination/'job.json'),str(destination)],check=True,stdout=log,stderr=subprocess.STDOUT)
        def image(p):return np.memmap(p,np.uint8,'r',shape=(h,w,4))
        before=image(destination/'reference.bin');after=image(destination/'candidate.bin');captured=image(folder/fs['warped_world']['file'])
        valid=(before[:,:,3]>0)&(before[:,:,3]==after[:,:,3]);changed=np.any(before[:,:,:3]!=after[:,:,:3],axis=2)
        result=dict(frame=record['frame'],realEye=eye,mode=record['mode'],nativeTargetScoreOnly=True,
            changedPixels=int(changed.sum()),ownershipExact=bool(np.array_equal(before[:,:,3],after[:,:,3])),
            referenceReplayMAE=float(np.abs(before[:,:,:3].astype(np.int16)-captured[:,:,:3])[valid].mean()),
            execution=read(destination/'result.json')['frames'][0])
        if record['nativeReferenceValid']:
            native=atlas[:,target*w:(target+1)*w,:3]
            for name,mask in [('covered',valid),('changed',valid&changed)]:
                result[name]=dict(pixels=int(mask.sum()),beforeMAE=float(np.abs(before[:,:,:3].astype(np.int16)-native)[mask].mean()),
                    afterMAE=float(np.abs(after[:,:,:3].astype(np.int16)-native)[mask].mean()))
            for name,a in [('native',native),('before',before[:,:,:3]),('after',after[:,:,:3]),('difference',np.clip(np.abs(after[:,:,:3].astype(np.int16)-native)*8,0,255))]:
                Image.fromarray(a.astype(np.uint8)).resize((900,900)).save(destination/f'{name}.png')
        write(destination/'comparison.json',result);reports.append(result)
    write(OUT/'recorded-appearance/comparison.json',dict(captures=reports,nativeTargetScoreOnly=True,
        limitation='Frozen captured world/history/water before player/UI; live temporal appearance and total performance still require observation.'))
    print(json.dumps(reports,indent=2))


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--version',type=int,default=317)
    parser.add_argument('--variant',default='');parser.add_argument('--reference-version',type=int,default=318)
    parser.add_argument('--capture-version',type=int,default=316);args=parser.parse_args()
    REFERENCE_VERSION=args.reference_version
    CAPTURE_VERSION=args.capture_version
    OUT=ART/f'v{args.version}-direct-render-benchmark'
    if args.variant:
        if Path(args.variant).name!=args.variant:raise ValueError('variant must be a single directory name')
        OUT=OUT/args.variant
    main()
