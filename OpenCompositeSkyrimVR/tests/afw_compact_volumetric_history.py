"""V183: reuse compact previous light and depth at verified temporal boundaries."""
import argparse
import collections
import json
from pathlib import Path
import shutil

import afw_compact_motion_owner as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v183-volumetric-history'
PRIOR=previous.BASE
trace=previous.trace
read=previous.read
write=previous.write
TARGETS=[68,69,70,71,72,73,1,13,7]


def analyze():
    BASE.mkdir(exist_ok=True)
    path=next((PRIOR/'runtime').glob('*/execution.jsonl'))
    rows=[json.loads(l) for l in path.open()]
    summary=next(r for r in rows if r['event']=='summary')
    assert not summary['failed'] and summary['reason']=='complete'
    states={r['id']:r for r in rows if r['event']=='state'}
    worlds=sorted(r['frame'] for r in rows if r['event']=='frame_begin' and r['phase']==3)
    scene=[json.loads(l) for l in next((PRIOR/'runtime').glob('*/compact-scene.jsonl')).open()]
    report=[]
    last_output=None
    for frame in worlds:
        records=[r for r in scene if r.get('frame')==frame]
        motion=next(r for r in records if r['event']=='connected_compute' and r['kernel']=='deferred_composite')
        end=next(r for r in records if r['event']=='depth_stream_end')['report']
        assert motion['success'] and motion['motionCoverageComplete'] and not motion['nativeSeedTargets']
        assert not end['failures'] and end['allocationFailure'] is None
        slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['frame']==frame)
        ids={(s['kind'],s['target']):s['resource'] for s in slots}
        commands=[r for r in rows if r['event']=='command' and r['frame']==frame]
        applies=[r for r in commands if (states[r['state']].get('ps') or {}).get('sha256')==
            'b41509b62ae8ef25d57831119792d52718847c77d6c24d3c04911be3eed5d81d']
        assert len(applies)==1
        apply=applies[0];state=states[apply['state']]
        binds={b['slot']:b['view']['resource'] for b in state['ps']['bindings'] if b.get('view')}
        out=state['outputs'][0]['resource']
        assert binds[0]==ids[1,0] and binds[6]==ids[1,1] and out in (ids[0,43],ids[0,44])
        assert binds[1] in (ids[0,43],ids[0,44]) and binds[1]!=out
        if last_output is not None:assert binds[1]==last_output
        last_output=out
        writers=[]
        for command in commands:
            st=states[command['state']]
            outputs=[v['resource'] for v in st.get('outputs',[]) if v]
            outputs += [b['view']['resource'] for b in (st.get('cs') or {}).get('bindings',[])
                if b.get('type')==4 and b.get('view')]
            if out in outputs:writers.append(command['ordinal'])
        assert writers==[apply['ordinal']], 'Previous-light candidate has another writer'
        copies=[r for r in rows if r['event']=='resource_operation' and r.get('frame')==frame and r.get('destination')==ids[1,1]]
        assert len(copies)==2 and all(r['operation']=='CopyResource' and r['source']==ids[1,0] and r['order']>apply['order'] for r in copies)
        report.append(dict(frame=frame,motion=motion,streamFailures=end['failures'],applyOrdinal=apply['ordinal'],
            outputResource=out,previousLightResource=binds[1],unblurredOutputWriters=writers,depthHistoryCopies=copies))
    assert len(worlds)==2 and worlds[1]==worlds[0]+1
    result=dict(capture=str(path),captureSHA256=sha(path),summary=summary,worlds=report,
        conclusions=['Both world frames have complete finite owned motion and no stream failures.',
            'The next apply reads the previous unblurred apply output. V blur writes the opposite ping-pong target.',
            'Depth history is copied from connected main depth twice after apply; preserve the last observed copy, not frame-end main depth.',
            'First captured world frame bootstraps only for the bounded comparison. The second must have no native temporal seeds.'],
        wholePipelineReady=False,performanceMeasured=False)
    write(PRIOR/'interpretation.json',result)
    write(BASE/'native-history-contract.json',result)
    print('V182 passed; unblurred light and observed depth-copy history boundaries verified.')


def prepare():
    BASE.mkdir(exist_ok=True)
    job=read(PRIOR/'scene-job.json');job['connectedVolumetricHistory']=True
    job['candidateDefinition']='Compact previous unblurred light and observed depth-copy history; first offscreen frame bootstraps, second is owned'
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=TARGETS;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=183;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    # Same fourteen hardware/WARP suites, with two-frame history ownership
    # and failure controls in the volumetric suite. Shader assets are unchanged.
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
    changed={'AFWCompactSceneTrial.h','AFWCompactDepthStream.h','AFWCompactVolumetricTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json')
    assert job['programs']==old['programs'] and len(job['programs'])==112
    assert {k:v for k,v in job.items() if k not in ('connectedVolumetricHistory','candidateDefinition')}=={
        k:v for k,v in old.items() if k not in ('connectedVolumetricHistory','candidateDefinition')}
    assert (job['width'],job['height'])==(7294,3647) and job['connectedColorTargets']==TARGETS
    assert job['connectedVolumetricHistory'] is True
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
                assert r['ownedHistoryTested'] and r['nativeHistoryPoisoned'] and len(r['historyCases'])==8 and r['historyNegativeCases']>=56
                assert all(e['interiorMax']==0 for case in r['historyCases'] for e in case['check']['eyes'])
                assert all(case['historySensitivePixels']>0 if case['temporalWeight']>0 else case['historySensitivePixels']==0 for case in r['historyCases'])
                assert len(r['cases'])==8 and r['negativeCases']>=24 and r['finalCompositeConnected'] and r['missingProducerRejected']
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=11 and r['connectedMotionTested'] and r['nativeMotionPoisoned']
                assert [c['coverageComplete'] for c in r['connectedMotionCases']]==[True,False]
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactVolumetricHistory.h'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','known-programs.json','capture.request','native-history-contract.json','tested-binaries.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V183 verified: 14 GPU checks, two-frame owned history, poisoned-native and discontinuity controls.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=TARGETS,connectedColorFrameLimit=2,connectedVolumetric=True,connectedMotion=True,connectedVolumetricHistory=True,
        traceColorDraws=False,traceColorFullResolution=False,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V183 armed; no game launch.')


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
                historyCommits=[r for r in records if r['event']=='volumetric_history_commit'],
                historyOwned=any(r.get('temporalHistoryConnected') for r in stages),
                motionComplete=len(motion)==1 and motion[0].get('motionCoverageComplete') and motion[0].get('success'),
                volumetricComplete=len(stages)==4 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages)))
        runs.append(dict(path=str(path),worldFrames=frames))
    write(BASE/'history-owner-report.json',dict(runs=runs,perDrawColorTraceIntentionallyDisabled=True,performanceMeasured=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
