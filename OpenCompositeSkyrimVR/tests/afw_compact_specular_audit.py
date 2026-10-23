"""V202: localize specular divergence and account for remaining native imports."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_water_history as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v202-specular-audit'
PRIOR = previous.BASE
CAPTURE = PRIOR/'runtime/148756-2185071078/execution.jsonl'
trace = previous.trace
read, write = previous.read, previous.write
CHANGED = {'AFWCompactDepthStream.h', 'AFWCompactSceneTrial.h', 'AFWCompactSceneTrialTests.cpp'}
PREFIXES = ('water-sampling', 'water-inputs', 'reflections', 'manifest', 'bloom-chain',
            'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain',
            'inactive-inputs', 'full-color-trace')


def native_dependencies(capture, frames):
    """Binding evidence, not a claim that every declared read executes."""
    resources, states, shaders, targets = {}, {}, {}, {}
    uses, writers = Counter(), defaultdict(list)
    for line in capture.open():
        r = json.loads(line); event = r['event']
        if event == 'resource': resources[r['id']] = r
        elif event == 'shader': shaders[r['sha256']] = r
        elif event == 'native_targets':
            targets.update({s['resource']:(s['kind'],s['target']) for s in r['slots']})
        elif event == 'state': states[r['id']] = r
        elif event == 'command' and r['frame'] in frames:
            s = states[r['state']]
            for stage in ('vs','ps','cs'):
                program = s.get(stage)
                if not program: continue
                for b in program.get('bindings',[]):
                    rid = (b.get('view') or {}).get('resource')
                    resource = resources.get(rid,{})
                    decl = next((x for x in shaders[program['sha256']].get('bindings',[])
                                 if x['slot']==b['slot'] and x.get('type')==b.get('type')), {})
                    shadow = targets.get(rid)==(0,18) or decl.get('name')=='ScreenSpaceShadows::ScreenSpaceShadowsTexture'
                    if b.get('type') in (1,2,5,7) and shadow:
                        uses[(r['frame'],rid,stage,b['slot'],decl.get('name',''),program['sha256'])] += 1
                    if b.get('type') in (4,6,8,9,10,11) and rid:
                        writers[(r['frame'],rid)].append(dict(order=r['order'],kind=r['kind'],shader=program['sha256'],groups=r.get('groups')))
            for output in s.get('outputs',[]):
                if output:
                    writers[(r['frame'],output['resource'])].append(dict(order=r['order'],kind=r['kind'],shader=(s.get('ps')or{}).get('sha256')))
    groups = defaultdict(list)
    for (frame,rid,stage,slot,name,shader),count in uses.items():
        groups[(frame,rid)].append(dict(stage=stage,slot=slot,name=name,shader=shader,bindingOccurrences=count))
    return [dict(frame=f,resource=rid,nativeTarget=targets.get(rid),
                 descriptor={k:resources[rid].get(k) for k in ('width','height','format','bind','arraySize')},
                 consumers=items,writers=writers[(f,rid)]) for (f,rid),items in groups.items()]


def analyze():
    BASE.mkdir(parents=True,exist_ok=True)
    rows = read(PRIOR/'water-material-report.json')['runs'][0]['frames']
    assert len(rows)==2
    result=[]
    for index,f in enumerate(rows):
        d=f['streamReport']
        assert f['complete'] and f['waterHistoryComplete'] and f['waterBlendSourceComplete'] and not d['failures']
        for name in ('waterHistory','alphaHistory','exposureHistory','volumetricHistory'):
            h=d[name]; assert h['committed'] and h['bootstrap']==(index==0)
            if index: assert h['ready'] and h['previousFrame']==rows[index-1]['frame']
        result.append(dict(frame=f['frame'],draws=d['draws'],waterDraws=d['waterMaterials']['draws'],
            complete=True,histories={n:d[n] for n in ('waterHistory','alphaHistory','exposureHistory','volumetricHistory')},
            nativeSeedBatches=d['nativeColorInputSeeds'],postNativeInputs=[dict(passName=p['pass'],inputs=p['nativeSeedInputs'])
                for p in d['postEvents'] if p['nativeSeedInputs']]))
    images=[]
    for line in CAPTURE.with_name('compact-scene.jsonl').open():
        r=json.loads(line)
        if r.get('frame')!=rows[0]['frame'] or r['event']!='color_sequence':continue
        for x in r['results']:
            if x.get('target') in (1,69,71):
                c=x.get('comparison',{})
                images.append(dict(target=x['target'],eye=x['eye'],**{k:c[k] for k in
                    ('changedPixels','linearHDRDifference','unormDifference') if k in c}))
    evidence=dict(frames=result,firstConsumerImages=images,capture=str(CAPTURE),captureSHA256=sha(CAPTURE),
        remainingShadowBindings=native_dependencies(CAPTURE,{f['frame'] for f in rows}),performanceMeasured=False,
        conclusion='Owned water history passed both frames; later post inputs use compact histories and separate native UI. '
                   'Native shadow masks remain. Right-eye specular differences require localization; execution completeness is not pixel equality.')
    write(BASE/'v201-evidence.json',evidence);write(PRIOR/'interpretation.json',evidence)


def prepare():
    BASE.mkdir(parents=True,exist_ok=True)
    job=read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V202 unchanged rendering with bounded native-import accounting and a full-resolution specular-only draw trace',
               traceColorDraws=True,traceColorFullResolution=True,traceColorTargets=[69])
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request','overlay-manifest.json'):
        shutil.copyfile(PRIOR/name,BASE/name)
    if not (BASE/'overlay').exists():shutil.copytree(PRIOR/'overlay',BASE/'overlay')
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=202;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.CAPTURE=CAPTURE;previous.prepare=prepare
    previous.tests()
    exe=INPUT/'build/vs/Release/OCUAFWCompactColorTraceTests.exe';digest=sha(exe)
    for device in ('hardware','warp'):
        subprocess.run([str(exe),device,str(BASE/f'full-color-trace-{device}.json'),'dense'],check=True)
    assert sha(exe)==digest
    ids=read(BASE/'tested-binaries.json');ids[exe.name]=digest;write(BASE/'tested-binaries.json',ids)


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
    old=read(PRIOR/'scene-job.json');allowed={'candidateDefinition','traceColorDraws','traceColorFullResolution','traceColorTargets'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in old.items() if k not in allowed}
    assert len(job['programs'])==135 and (job['width'],job['height'])==(7294,3647)
    assert job['traceColorTargets']==[69] and job['traceColorFullResolution'] and job['traceColorDraws']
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
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactSeedAudit.h'}
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);sources=[]
    for p in sorted(paths):
        dst=folder/p.name;shutil.copyfile(p,dst);sources.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','overlay-manifest.json',
        'tested-binaries.json','v201-evidence.json','observed-program-coverage.json','scissor-native-coverage.json','sampling-negative-controls.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=sources,
        assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],reusedAssets=list(inherited.values()),
        baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V202 verified: unchanged shaders, native seed accounting and bounded specular trace.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,connectedColorTargets=trace.TARGETS,
             connectedColorFrameLimit=2,traceColorTargets=[69],connectedWaterHistory=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V202 armed; no game launch.')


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


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('analyze','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
