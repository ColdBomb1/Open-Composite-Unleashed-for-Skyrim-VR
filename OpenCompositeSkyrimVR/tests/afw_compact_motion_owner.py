"""V182: retain geometry motion; complete sky motion without a stereo seed."""
import argparse
import collections
import json
from pathlib import Path
import shutil

import afw_compact_volumetric_chain as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v182-motion-owner'
PRIOR=previous.BASE
trace=previous.trace
read=previous.read
write=previous.write
TARGETS=[68,69,70,71,72,73,1,13,7]


def analyze():
    BASE.mkdir(exist_ok=True)
    path=next((PRIOR/'runtime').glob('*/execution.jsonl'))
    rows=[json.loads(l) for l in path.open()]
    assert any(r['event']=='header' for r in rows)
    summary=next(r for r in rows if r['event']=='summary')
    assert not summary['failed'] and summary['reason']=='complete'
    states={r['id']:r for r in rows if r['event']=='state'}
    programs={p['original']['sha256'] for p in read(PRIOR/'scene-job.json')['programs']}
    worlds=sorted(r['frame'] for r in rows if r['event']=='frame_begin' and r['phase']==3)
    scene=[json.loads(l) for l in next((PRIOR/'runtime').glob('*/compact-scene.jsonl')).open()]
    report=[]
    for frame in worlds:
        stages=[r for r in scene if r.get('frame')==frame and
            ((r['event']=='connected_post' and r['pass'].startswith('volumetric_')) or
             (r['event']=='connected_compute' and r['kernel'].startswith('volumetric_')))]
        assert len(stages)==4 and all(r['success'] and len(r['results'])==2 for r in stages)
        compact=[]
        for r in stages:
            compact.append(dict(role=r.get('pass',r.get('kernel')),success=r['success'],
                eyes=[dict(eye=e['eye'],changedPixels=e['comparison']['changedPixels'],
                    numeric=e['comparison'].get('linearHDRDifference')) for e in r['results']]))
        slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['frame']==frame)
        rid=next(r['resource'] for r in slots if r['kind']==0 and r['target']==7)
        pairs=collections.Counter();commands=[]
        for r in rows:
            if r['event']!='command' or r['frame']!=frame:continue
            s=states[r['state']]
            if any(v and v.get('resource')==rid for v in s.get('outputs',[])):
                pair=(s['vs']['sha256'],s['ps']['sha256']);assert all(h in programs for h in pair)
                pairs[pair]+=1;commands.append(r['ordinal'])
        operations=[r for r in rows if r['event']=='resource_operation' and r.get('frame')==frame and
            (r.get('destination')==rid or r.get('source')==rid or (r.get('view') or {}).get('resource')==rid)]
        assert commands and not operations, 'Native motion initialization changed; inspect before staging'
        report.append(dict(frame=frame,volumetricStages=compact,motionDraws=len(commands),
            allMotionRasterProgramsAvailable=True,motionResourceOperations=operations,
            pairs=[dict(vs=k[0],ps=k[1],count=n) for k,n in sorted(pairs.items())]))
    assert len(report)==2
    interpretation=dict(capture=str(path),captureSHA256=sha(path),summary=summary,worlds=report,
        menuFramesAreNotFullWorldChains=True,wholePipelineReady=False,performanceMeasured=False,
        conclusions=['All four volumetric stages complete in both world frames; menu phase runs only application and is not a full-chain failure.',
            'No nonfinite HDR samples in volumetric comparisons. Sparse/outlying image differences remain; whole-image equality is not claimed.',
            'Motion has no observed native frame clear. All raster writers are in the existing compact bank, but deferred currently overwrites their scratch output with a stereo crop.',
            'Retain motion starting from an invalid sentinel, let geometry plus deferred sky replace it, and reject any remaining nonfinite pixel.'])
    write(PRIOR/'interpretation.json',interpretation)
    write(BASE/'native-motion-contract.json',interpretation)
    print('V181 world volumetric chains complete; all motion raster writers available.')


def prepare():
    BASE.mkdir(exist_ok=True)
    job=read(PRIOR/'scene-job.json');job['connectedColorTargets']=TARGETS
    job['candidateDefinition']='Retained geometry motion plus sky completion; no native motion crop; offscreen nonfinite coverage gate'
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=TARGETS;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=182;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    # Same fourteen hardware/WARP suites, with the new motion coverage cases
    # added to the compute suite. Shader assets stay exactly those from V181.
    previous.BASE=BASE;previous.prepare=prepare
    # Compute suite's active Burley fixture needs the unchanged V181 overlay.
    (BASE/'overlay').mkdir(exist_ok=True)
    for src in (PRIOR/'overlay').rglob('*'):
        if src.is_file():
            dst=BASE/'overlay'/src.relative_to(PRIOR/'overlay');dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(src,dst)
    previous.tests()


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
    changed={'AFWCompactSceneInputs.h','AFWCompactSceneTrial.h','AFWCompactDepthStream.h',
        'AFWCompactConnectedCompute.h','AFWCompactSceneComparison.h','AFWCompactComputeChainTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json')
    assert job['programs']==old['programs'] and len(job['programs'])==112
    assert {k:v for k,v in job.items() if k not in ('connectedColorTargets','candidateDefinition')}=={
        k:v for k,v in old.items() if k not in ('connectedColorTargets','candidateDefinition')}
    assert (job['width'],job['height'])==(7294,3647) and job['connectedColorTargets']==TARGETS
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('manifest','volumetric','post-chain','scene','scene-r32','depth-chain','compute-chain'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            if prefix=='manifest':
                assert r['programs']==112 and r['createdShaders']==336 and r['productionTrialInitialized'] and r['productionCaptureInitialized']
                assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['controlRejection']=='trial_raster_phase_bank'
            if prefix=='volumetric':
                assert len(r['cases'])==8 and r['negativeCases']>=24 and r['finalCompositeConnected'] and r['missingProducerRejected']
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=11 and r['connectedMotionTested'] and r['nativeMotionPoisoned']
                assert [c['coverageComplete'] for c in r['connectedMotionCases']]==[True,False]
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'tests/AFWCompactMotionFixture.h'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','known-programs.json','capture.request','native-motion-contract.json','tested-binaries.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V182 verified: 14 GPU checks, retained motion, native-poison and incomplete-coverage controls.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=TARGETS,connectedColorFrameLimit=2,connectedVolumetric=True,connectedMotion=True,
        traceColorDraws=False,traceColorFullResolution=False,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V182 armed; no game launch.')


def collect():
    configure();trace.collect();runs=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()];frames=[]
        for frame in sorted({r['frame'] for r in rows if r.get('phase')==3}):
            records=[r for r in rows if r.get('frame')==frame]
            motion=[r for r in records if r['event']=='connected_compute' and r['kernel']=='deferred_composite']
            stages=[r for r in records if (r['event']=='connected_post' and r['pass'].startswith('volumetric_')) or
                (r['event']=='connected_compute' and r['kernel'].startswith('volumetric_'))]
            frames.append(dict(frame=frame,motion=motion,volumetricStages=stages,
                motionComplete=len(motion)==1 and motion[0].get('motionCoverageComplete') and motion[0].get('success'),
                volumetricComplete=len(stages)==4 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages)))
        runs.append(dict(path=str(path),worldFrames=frames))
    write(BASE/'motion-owner-report.json',dict(runs=runs,perDrawColorTraceIntentionallyDisabled=True,performanceMeasured=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
