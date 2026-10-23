"""V203: isolate terrain specular inputs without changing native rendering."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import uuid

import afw_compact_water_history as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v203-terrain-isolation'
PRIOR = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v202-specular-audit'
CAPTURE = PRIOR/'runtime/105784-2217067062/execution.jsonl'
trace = previous.trace
read, write = previous.read, previous.write
CHANGED = {'AFWCompactSceneTrial.h', 'AFWCompactSceneTrialTests.cpp', 'AFWNativeExecutionCapture.h', 'AFWCommandConstantTests.cpp'}
PREFIXES = ('water-sampling', 'water-inputs', 'reflections', 'manifest', 'bloom-chain',
            'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain',
            'inactive-inputs', 'full-color-trace', 'command-constants', 'execution',
            'terrain-vertices', 'terrain-noise-806c8ce', 'terrain-noise-6ca35c29')


def analyze():
    BASE.mkdir(parents=True,exist_ok=True)
    rows = read(PRIOR/'water-material-report.json')['runs'][0]['frames']
    assert len(rows)==2
    counts=[]
    for f in rows:
        d=f['streamReport'];a=d['nativeSeedAudit']
        assert f['complete'] and not d['failures'] and a['batches']==d['nativeColorInputSeeds']
        assert a['unrecordedBatches']==a['omittedBindingOccurrences']==0
        counts.append(dict(frame=f['frame'],draws=d['draws'],nativeSeedBatches=a['batches'],
            imports=[dict(kind=x['bindings'][0]['input']['kind'],target=x['bindings'][0]['input']['target'],batches=x['batches']) for x in a['images']]))
    captures=[json.loads(l) for l in CAPTURE.with_name('compact-scene.jsonl').open()]
    traceRow=next(r for r in captures if r['event']=='color_trace')
    assert not traceRow['failures']
    records=traceRow['records'];jumps=[]
    for eye in (0,1):
        last=0
        for r in records:
            if r['eye']!=eye:continue
            if r['changedPixels']-last>1000:jumps.append(dict(r,increase=r['changedPixels']-last))
            last=r['changedPixels']
    checks=read(PRIOR/'specular-crosscheck.json');assert all(x['equal'] and not x['nonfinite'] for x in checks)
    evidence=dict(frames=counts,specularCrosscheck=checks,largestJumps=sorted(jumps,key=lambda x:x['increase'],reverse=True)[:12],
        capture=str(CAPTURE),captureSHA256=sha(CAPTURE),performanceMeasured=False,
        conclusion='Both frames completed. Right-eye specular diverges most on landscape draws1410/1411/1432. Native shadow18/provider45 remain world inputs; UI14 stays separate. Exact CPU/GPU trace agreement does not qualify final image equality.')
    write(BASE/'v202-evidence.json',evidence);write(PRIOR/'interpretation.json',evidence)


def prepare():
    BASE.mkdir(parents=True,exist_ok=True)
    job=read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V203 isolate landscape specular and normals with native vs compact depth and exact selected pixel constants',
               traceColorDraws=True,traceColorFullResolution=True,traceColorTargets=[69])
    terrainVS=next(p['original']['sha256'] for p in job['programs'] if p['original']['sha256'].startswith('7047ac61'))
    terrainPS=[next(p['original']['sha256'] for p in job['programs'] if p['original']['sha256'].startswith(h)) for h in ('806c8ce','6ca35c29')]
    job.update(compareNativeDepth=True,comparisonColorTargets=[69,71],cases=[dict(family='landscape/'+h[:8],vs=terrainVS,ps=h,sampleStride=1) for h in terrainPS])
    write(BASE/'scene-job.json',job)
    for name in ('capture.request','overlay-manifest.json'):
        shutil.copyfile(PRIOR/name,BASE/name)
    known=read(PRIOR/'known-programs.json');known['pixelConstantShaders']=terrainPS;write(BASE/'known-programs.json',known)
    if not (BASE/'overlay').exists():shutil.copytree(PRIOR/'overlay',BASE/'overlay')
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=203;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.CAPTURE=CAPTURE;previous.prepare=prepare
    previous.tests()
    exe=INPUT/'build/vs/Release/OCUAFWCompactColorTraceTests.exe';digest=sha(exe)
    for device in ('hardware','warp'):
        subprocess.run([str(exe),device,str(BASE/f'full-color-trace-{device}.json'),'dense'],check=True)
    assert sha(exe)==digest
    ids=read(BASE/'tested-binaries.json');ids[exe.name]=digest;write(BASE/'tested-binaries.json',ids)
    additional = {'command-constants':'OCUAFWCommandConstantTests.exe',
                  'execution':'OCUAFWNativeExecutionTests.exe'}
    for prefix,name in additional.items():
        exe=INPUT/'build/vs/Release'/name;digest=sha(exe)
        for device in ('hardware','warp'):
            scratch=BASE/f'{prefix}-{device}-{uuid.uuid4().hex[:8]}'
            subprocess.run([str(exe),device,str(scratch),str(BASE/f'{prefix}-{device}.json')],check=True)
        assert sha(exe)==digest;ids[name]=digest
    exe=INPUT/'build/vs/Release/OCUAFWObservedSceneConstantsTests.exe';digest=sha(exe)
    source=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v133-native-replay/20261002-193813-594996/camera-sources/native'
    for device in ('hardware','warp'):
        subprocess.run([str(exe),device,str(source),str(BASE/'overlay'),str(PRIOR/'shader-review/terrain-vertices.json'),
                        str(BASE/f'terrain-vertices-{device}.json')],check=True)
    assert sha(exe)==digest;ids[exe.name]=digest
    exe=INPUT/'build/vs/Release/OCUAFWMaterialNoisePrefixTests.exe';digest=sha(exe)
    for prefix in ('806c8ce','6ca35c29'):
        for device in ('hardware','warp'):
            subprocess.run([str(exe),device,str(PRIOR/f'shader-review/{prefix}-noise.json'),
                            str(BASE/f'terrain-noise-{prefix}-{device}.json')],check=True)
    assert sha(exe)==digest;ids[exe.name]=digest;write(BASE/'tested-binaries.json',ids)


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployed=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployed and deployed['status']=='deployed':
        originals={x['path']:x for x in deployed['originals']}
        for item in prior['baseline']:
            p=Path(item['path']);old=originals.get(str(p))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(p)==deployed['candidateInputSHA256' if p.suffix=='.dll' else 'testIniSHA256']
            else: assert sha(p)==item['sha256']
        assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    else: baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==trace.census.ORIGINAL_CS
    installed=installed_sources()
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in CHANGED: assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json');allowed={'candidateDefinition','traceColorDraws','traceColorFullResolution','traceColorTargets','compareNativeDepth','comparisonColorTargets','cases'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in old.items() if k not in allowed}
    assert len(job['programs'])==135 and (job['width'],job['height'])==(7294,3647)
    assert job['traceColorTargets']==[69] and job['traceColorFullResolution'] and job['traceColorDraws']
    assert job['compareNativeDepth'] and job['comparisonColorTargets']==[69,71] and len(job['cases'])==2
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    for p in (BASE/'overlay').rglob('*'):
        if p.is_file():assert sha(p)==sha(PRIOR/'overlay'/p.relative_to(BASE/'overlay'))
    reports=[]
    for device in ('hardware','warp'):
        for prefix in PREFIXES:
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0,path
            if prefix in ('scene','scene-r32'):
                assert r['nativeSeedAccountingTested'] and r['selectedTraceTargetsTested'] and r['scissorPixelsMatchNative']
                assert r['selectedComparisonMRTsTested'] and r['nativeAndCompactDepthComparisonTested']
            if prefix=='command-constants':assert r['selectedPixelConstantsTested']
            if prefix=='terrain-vertices':assert r['bitwiseDifferentComponents']==0 and r['capturedUploads']==5
            if prefix.startswith('terrain-noise-'):assert all(x['changed']==0 for x in r['reports'])
            if prefix=='manifest':
                assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['createdShaders']==405 and r['productionCaptureInitialized']
            if prefix=='full-color-trace':
                assert r['fullResolutionTested'] and r['cpuThresholdReferenceTested'] and r['queryCoveragePreserved']
            if prefix=='post-chain':
                h=r['waterHistory'];assert h['passed'] and h['negativeCases']==192
                for case in h['cases']:
                    assert all(f['historyImportExact'] for f in case['frames'])
                    if not case['moving']:assert all(f['exactOutputs']==4 for f in case['frames'])
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    known=read(BASE/'known-programs.json')
    assert known['pixelConstantShaders']==[x['ps'] for x in job['cases']]
    expectedKnown=read(PRIOR/'known-programs.json');expectedKnown['pixelConstantShaders']=known['pixelConstantShaders']
    assert known==expectedKnown
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'tests/AFWCommandConstantTests.cpp',INPUT/'src/AFWCompactSeedAudit.h'}
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);sources=[]
    for p in sorted(paths):
        dst=folder/p.name;shutil.copyfile(p,dst);sources.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','overlay-manifest.json',
        'tested-binaries.json','v202-evidence.json','observed-program-coverage.json','scissor-native-coverage.json','sampling-negative-controls.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    assets += [p for p in (PRIOR/'shader-review').iterdir() if p.suffix in ('.json','.dxbc')]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=sources,
        assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],reusedAssets=list(inherited.values()),
        baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V203 verified: terrain material/depth isolation; native shaders, provider sources and display unchanged.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,connectedColorTargets=trace.TARGETS,
             connectedColorFrameLimit=2,traceColorTargets=[69],comparisonColorTargets=[69,71],compareNativeDepth=True,connectedWaterHistory=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V203 armed; no game launch.')


def collect():
    previous.BASE=BASE;previous.configure=configure;previous.collect()
    runs=[]
    for run in read(BASE/'water-material-report.json')['runs']:
        frames=[]
        for f in run['frames']:
            d=f['streamReport'];a=d.get('nativeSeedAudit',{})
            frames.append(dict(frame=f['frame'],complete=f['complete'],accountingComplete=
                a.get('batches')==d['nativeColorInputSeeds'] and a.get('unrecordedBatches')==0 and a.get('omittedBindingOccurrences')==0,
                nativeSeedAudit=a))
        runs.append(dict(path=run['path'],frames=frames))
    write(BASE/'native-seed-report.json',dict(runs=runs,performanceMeasured=False))
    checks=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()]
        for r in rows:
            if r['event']!='color_trace':continue
            records=r['records'];assert all(x['target']==69 for x in records)
            consumers=[x for x in rows if x['event']=='color_sequence' and x['frame']==r['frame']]
            for eye in (0,1):
                last=next(x for x in reversed(records) if x['eye']==eye)
                final=next(x for x in consumers[0]['results'] if x['target']==69 and x['eye']==eye)['comparison']
                checks.append(dict(frame=r['frame'],eye=eye,gpuChanged=last['changedPixels'],cpuChanged=final['changedPixels'],
                    equal=last['changedPixels']==final['changedPixels'],traceFailures=r['failures'],nonfinite=last['nonfinite']))
    write(BASE/'specular-crosscheck.json',checks)
    isolated=[];material=[]
    selected=set(read(BASE/'known-programs.json')['pixelConstantShaders'])
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in path.open():
            r=json.loads(line)
            if r['event'] not in ('comparison','coverage_rejected','rejected'):continue
            if r.get('ps') not in selected:continue
            isolated.append(r)
        execution=path.with_name('execution.jsonl');states={};resourceBytes={};snapshots=0;missing=[]
        for line in execution.open():
            r=json.loads(line)
            if r['event']=='state':states[r['id']]=r
            elif r['event']=='resource':resourceBytes[r['id']]=r.get('bytes')
            elif r['event']=='command':
                if (states[r['state']].get('ps') or {}).get('sha256') not in selected:continue
                for b in r.get('constantSamples',[]):
                    if b['stage']!='ps' or not b['resource']:continue
                    data=b['cpuContents']
                    if not data.get('available'):missing.append(dict(frame=r['frame'],order=r['order'],binding=b));continue
                    payload=execution.parent/'cpu-constants'/(data['sha256']+'.bin')
                    assert sha(payload)==data['sha256'] and payload.stat().st_size==resourceBytes[b['resource']]==data['bytes']
                    snapshots+=1
        material.append(dict(path=str(execution),verifiedBoundPixelSnapshots=snapshots,missing=missing))
    comparisons=[r for r in isolated if r['event']=='comparison']
    def complete_pair(row):
        if row.get('comparisonMode')!='native_and_compact_depth' or 'connectedFailure' in row:return False
        for key in ('results','connectedResults'):
            eyes=row.get(key,[])
            if {eye['eye'] for eye in eyes}!={0,1}:return False
            for eye in eyes:
                targets={image['sourceTarget']['target'] for image in eye['images']
                    if image.get('available') and image.get('sourceTarget',{}).get('kind')==0}
                if not {69,71}<=targets:return False
        return True
    missingPrograms=sorted(selected-{r['ps'] for r in comparisons if complete_pair(r)})
    write(BASE/'terrain-isolation-report.json',dict(materialConstants=material,comparisons=isolated,
        pairedDepthResultsComplete=bool(comparisons) and not missingPrograms and all(complete_pair(r) for r in comparisons),
        missingPairedPrograms=missingPrograms,performanceMeasured=False,
        note='Both isolated draws import current native material inputs. The results differ only in native-cropped versus connected compact depth. Compare these to the cumulative stream trace to separate material conversion, depth and upstream color-input errors.'))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('analyze','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
