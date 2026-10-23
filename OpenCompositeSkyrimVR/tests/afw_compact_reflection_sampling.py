"""V187: scoped one-eye reflection samplers and precise contract evidence."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import afw_compact_reflection_chain as previous
from verify_afw_compact_boundaries import ROOT,INPUT,GAME,baseline,installed_sources,sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v187-reflection-sampling'
PRIOR=previous.BASE
trace=previous.trace
read=previous.read
write=previous.write

def analyze():
    BASE.mkdir(exist_ok=True)
    old=read(PRIOR/'reflection-chain-report.json');assert len(old['runs'])==1
    frames=old['runs'][0]['frames'];assert len(frames)==2
    assert all(f['streamReport']['firstFailure']['reason']=='reflection_draw_contract' for f in frames)
    run=Path(old['runs'][0]['path']).parent
    states={};resources={};targets={};evidence=[];summary=None
    for line in (run/'execution.jsonl').open():
        r=json.loads(line)
        if r['event']=='state':states[r['id']]=r
        if r['event']=='resource':resources[r['id']]=r
        if r['event']=='native_targets':targets={s['resource']:(s['kind'],s['target']) for s in r['slots']}
        if r['event']=='summary':summary=r
        if r['event']!='command' or r.get('phase')!=3:continue
        s=states[r['state']]
        if (s.get('ps') or {}).get('sha256')!='51e4483d6724f6c01829e62e4b751443460f7941a480df55df027ebd6c52d933':continue
        import struct
        cb=next(x for x in r['constantSamples'] if x['stage']=='ps' and x['slot']==2)
        data=(run/'cpu-constants'/(cb['cpuContents']['sha256']+'.bin')).read_bytes()
        x,y,n=struct.unpack_from('<ffI',data)
        assert abs(x*7294-1)<.00001 and abs(y*3647-1)<.00001 and 0<n<=16
        src=next(x['view']['resource'] for x in s['ps']['bindings'] if x['type']==2 and x['slot']==0)
        dst=s['outputs'][0]['resource']
        assert targets[src] in ((0,4),(0,5)) and targets[dst]==(0,6)
        assert (resources[src]['width'],resources[src]['height'],resources[src]['format'])==(7294,3647,28)
        assert (resources[dst]['width'],resources[dst]['height'],resources[dst]['format'])==(3647,1823,28)
        assert s['depth'] is None and cb['firstConstant']==0 and cb['constantCount']>=17 and len(data)>=272
        evidence.append(dict(frame=r['frame'],input=targets[src],output=targets[dst],texel=[x,y],samples=n,
            offsets=list(struct.unpack_from('<'+str(n*4)+'f',data,16)),constants=cb,
            samplerStateRecorded=False))
    assert len(evidence)==2 and summary['reason']=='complete' and not summary['failed']
    write(PRIOR/'interpretation.json',dict(summary=summary,worldFrames=frames,normalContractEvidence=evidence,
        conclusion='First reflection contract rejected both frames. Recorded image/constant predicates pass; live sampler state was not captured, so root cause is not proven.',performanceMeasured=False))
    write(BASE/'v186-evidence.json',dict(capture=str(run/'execution.jsonl'),captureSHA256=sha(run/'execution.jsonl'),normal=evidence,
        hypothesis='V186 accepts only explicit clamp point/linear samplers. V187 isolates sampler addressing while retaining filtering, and records exact predicates.',performanceMeasured=False))

def prepare():
    BASE.mkdir(exist_ok=True)
    job=read(PRIOR/'scene-job.json')
    job['candidateDefinition']='V187 connected compact reflection chain with scoped boundary samplers and exact rejection evidence'
    write(BASE/'scene-job.json',job)
    for n in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/n,BASE/n)
    return job

def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=previous.previous.previous.previous.TARGETS
    trace.prepare=prepare;trace.configure=configure;trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=187;trace.census.ARTIFACT=BASE;trace.census.verify=verify

def tests():
    prepare()
    names=['OpenCompositeInput.dll','OCUAFWCompactReflectionTests.exe','OCUAFWCompactManifestTests.exe',
        'OCUAFWCompactHDRTests.exe','OCUAFWCompactVolumetricTests.exe','OCUAFWCompactPostChainTests.exe',
        'OCUAFWCompactSceneTrialTests.exe','OCUAFWCompactDepthChainTests.exe','OCUAFWCompactComputeChainTests.exe']
    ids={n:sha(INPUT/'build/vs/Release'/n) for n in names}
    for device in ('hardware','warp'):
        jobs=[('OCUAFWCompactReflectionTests.exe',[BASE/'scene-job.json',BASE/f'reflections-{device}.json']),
            ('OCUAFWCompactManifestTests.exe',[BASE/'scene-job.json',previous.SHADOW/'scene-job.json',BASE/f'manifest-{device}.json']),
            ('OCUAFWCompactHDRTests.exe',[BASE/'scene-job.json',BASE/f'bloom-chain-{device}.json']),
            ('OCUAFWCompactVolumetricTests.exe',[BASE/'scene-job.json',BASE/f'volumetric-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe',[previous.previous.PRIOR/'scene-job.json',BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[BASE/f'scene-r32-{device}.json','r32']),
            ('OCUAFWCompactDepthChainTests.exe',[BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe',[BASE/f'compute-chain-{device}.json',previous.NATIVE,PRIOR/'overlay',BASE.parent/'v167-connected-raster-phase/overlay'])]
        for exe,args in jobs:subprocess.run([str(INPUT/'build/vs/Release'/exe),device,*map(str,args)],check=True)
    assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in names};write(BASE/'tested-binaries.json',ids)

def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployment=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status']=='deployed':
        originals={x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p=Path(item['path']);old=originals.get(str(p))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(p)==deployment['candidateInputSHA256' if p.suffix=='.dll' else 'testIniSHA256']
            else:assert sha(p)==item['sha256']
        assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==trace.census.ORIGINAL_CS
    installed=installed_sources()
    changed={'AFWCompactReflections.h','AFWCompactDepthStream.h','AFWCompactReflectionTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json');assert job['programs']==old['programs'] and len(job['programs'])==122
    assert (job['width'],job['height'])==(7294,3647) and job['connectedReflections']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('reflections','manifest','bloom-chain','volumetric','post-chain','scene','scene-r32','depth-chain','compute-chain'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path);assert r['passed'] and r['debugWarnings']==0
            if prefix=='manifest':assert r['programs']==122 and r['createdShaders']==366 and r['productionCaptureInitialized'] and r['manifestSHA256']==sha(BASE/'scene-job.json')
            if prefix=='reflections':assert r['samplerCases']==64 and r['negativeCases']>=48 and r['independentNativeOracle'] and r['nativeInputsPoisoned']
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactReflectionSampling.h'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','tested-binaries.json','v186-evidence.json')]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V187 verified: scoped reflection sampling and inherited connected pipeline checks.')

def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS,connectedColorFrameLimit=2,connectedReflections=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json');print('V187 armed; no game launch.')

def collect():
    configure();trace.collect();runs=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()];frames=[]
        for frame in sorted({r['frame'] for r in rows if r.get('phase')==3}):
            stages=[r for r in rows if r.get('frame')==frame and ((r['event']=='connected_post' and r['pass'] in previous.RASTER.values()) or
                (r['event']=='connected_compute' and r['kernel'] in previous.COMPUTE.values()))]
            end=next((r['report'] for r in rows if r.get('frame')==frame and r['event']=='depth_stream_end'),{})
            order=[r.get('pass',r.get('kernel')) for r in stages]
            frames.append(dict(frame=frame,stages=stages,streamReport=end,
                complete=len(stages)==5 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages),
                expectedOrder=order==['normal_downsample','ssr_raytrace','ssr_blur_h','ssr_blur_v','fog_reflections']))
        runs.append(dict(path=str(path),frames=frames))
    write(BASE/'reflection-chain-report.json',dict(runs=runs,performanceMeasured=False))

def restore():
    configure();trace.census.restore()

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
