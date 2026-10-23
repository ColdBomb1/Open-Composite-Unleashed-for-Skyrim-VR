"""V286: capture owned opaque color/depth for offline shoreline experiments."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_finished_pair as prior
from verify_afw_compact_boundaries import ROOT, INPUT, sha

suite=prior.suite
BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v286-water-refraction-evidence'
PRIOR=BASE.parent/'v285-water-motion-eye'
read,write=prior.read,prior.write
_configure=prior.configure
_test_ui=prior.test_ui
_verify=prior._verify
_deploy=suite.deploy


def configure():
    prior.BASE=BASE;prior.PRIOR=PRIOR
    _configure();suite.REGRESSION=BASE.parent/'v286-regression'
    suite.CHANGED |= {'Main.cpp','AFWCompactSceneTrial.h','AFWNativeExecutionCapture.h','AFWNativeExecutionTests.cpp','AFWCompactManifestTests.cpp','AFWFinishedUITests.cpp','AFWFinishedBoundary.h','AFWFinishedPairConsumer.h','AFWFinishedPairRoute.h','AFWFinishedFramePlayer.h','AFWFinishedEyePlayer.h','AFWFinishedEyeBackground.h','AFWFinishedPlayerTests.cpp','player-geometry-composite.hlsl','afw_target_ui.py','afw_private_player.py'}
    suite.owned.capture.VERSION=286;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWPreviousEyeConstants.h','AFWTemporalEyeTests.cpp'}
    suite.CHANGED |= {'afw_water_motion_analysis.py','test_afw_water_motion_analysis.py'}
    suite.CHANGED |= {'AFWFinishedWaterEvidence.h','afw_finished_output.py','test_afw_finished_output.py'}
    suite.CHANGED |= {'AFWCompactResourceMap.h','AFWFinishedFrameStorage.h','AFWFinishedFrameOutput.h','AFWCompactDepthStream.h','AFWFinishedFrameWarp.h','AFWFinishedFramePair.h','AFWFinishedPairConsumer.h','AFWFinishedFrameTests.cpp'}


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'selected-eye-report.json')['complete']
    job=read(PRIOR/'scene-job.json');job.update(finishAtUIReturn=True,submissionPairProbe=True,submissionBoundaryReference=True,submissionPairDisplay=True,submissionHistoryRequired=True,finishedSourceTransfer=True,finishedWaterEvidence=True,waterMotionEyeAlias=True,finishedWaterRefractionEvidence=True,
        finishedPlayerPrograms=read(BASE/'shaders/programs.json')[:4],finishedBackgroundProgram=read(BASE/'shaders/programs.json')[4],finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        candidateDefinition='V286 immutable owned pre-water color/depth evidence for shoreline depth diagnosis; V285 water motion fix retained, rendering unchanged, native renderer retained, no performance claim')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def test_ui():
    _test_ui()
    captured_background_check()
    test_original_water_shader()
    with (BASE/'submission-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_water_refraction_evidence.py'],check=True,stdout=log,stderr=subprocess.STDOUT)

    with (BASE/'output-boundary-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_finished_output.py'],check=True,stdout=log,stderr=subprocess.STDOUT)

    with (BASE/'motion-analysis-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_water_motion_analysis.py'],check=True,stdout=log,stderr=subprocess.STDOUT)

    with (BASE/'layer-replay-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_water_layer_replay.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def captured_background_check():
    import numpy as np
    # These two frames actually showed the defect. Reuse their immutable
    # geometry and input planes, with the current candidate shaders/binary.
    fixture=read(BASE.parent/'v280-world-background/saved-inputs.json')
    fixture['programs']=read(BASE/'shaders/programs.json')
    fixture['worldPrograms']=read(PRIOR/'scene-job.json')['finishedWarpPrograms']
    binary=INPUT/'build/vs/Release/OCUAFWFinishedPlayerTests.exe'
    results=[]
    for mode in ('repair','control'):
        job=dict(fixture)
        if mode=='control':job['programs']=job['programs'][:4]
        path=BASE/f'captured-{mode}.json';write(path,job)
        suite.private.invoke([binary,'hardware',path,BASE/f'captured-{mode}'],BASE/f'captured-{mode}.txt')
    for f in fixture['frames']:
        prefix=f"{f['frame']}-eye{f['eye']}"
        before=BASE/'captured-control'/f'{prefix}-combined.bin';after=BASE/'captured-repair'/f'{prefix}-combined.bin'
        a=np.fromfile(before,dtype='u1').reshape(-1,4);b=np.fromfile(after,dtype='u1').reshape(-1,4)
        known=a[:,3]>0;fixed=(a[:,3]==0)&(b[:,3]>0)
        assert np.array_equal(a[known],b[known]), 'background changed known pixels'
        assert np.count_nonzero(fixed)>1000 and np.all(b[fixed,3]==64)
        depthBefore=BASE/'captured-control'/f"{f['frame']}-depth.bin"
        depthAfter=BASE/'captured-repair'/f"{f['frame']}-depth.bin"
        assert sha(depthBefore)==sha(depthAfter)
        results.append(dict(frame=f['frame'],knownPixels=int(np.count_nonzero(known)),knownChanged=0,
            estimatedPixels=int(np.count_nonzero(fixed)),beforeSHA256=sha(before),afterSHA256=sha(after),depthUnchanged=True))
    write(BASE/'captured-background-proof.json',dict(passed=True,binarySHA256=sha(binary),
        results=results,qualityEquivalentToNative=False,missingEarlierHistory=True))


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'finishAtUIReturn','submissionPairProbe','submissionBoundaryReference','submissionPairDisplay','submissionHistoryRequired','finishedBackgroundProgram','finishedSourceTransfer','finishedWaterEvidence','waterMotionEyeAlias','finishedWaterRefractionEvidence'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[
        Path(__file__),Path(__file__).with_name('test_afw_water_refraction_evidence.py'),INPUT/'src/AFWFinishedBoundary.h',INPUT/'src/AFWFinishedPairConsumer.h',INPUT/'src/AFWSubmitSlotHook.h',INPUT/'src/AFWFinishedPairRoute.h',INPUT/'src/AFWFinishedFramePlayer.h',INPUT/'tests/AFWFinishedPlayerTests.cpp',
        ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeBackground.h',
        ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayer.h',
        ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/world-background.hlsl',
        ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/world-background-sample.hlsl',
        ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye/geometry-gap-repair.hlsl']
    kwargs['extra_sources'] += [INPUT/'src'/name for name in ('AFWCompactResourceMap.h','AFWFinishedFrameStorage.h','AFWFinishedFrameOutput.h','AFWCompactDepthStream.h','AFWFinishedFrameWarp.h','AFWFinishedFramePair.h','AFWFinishedPairConsumer.h')]
    kwargs['extra_sources'].append(INPUT/'tests/AFWFinishedFrameTests.cpp')
    kwargs['extra_sources'] += [Path(__file__).with_name('afw_water_motion_analysis.py'),Path(__file__).with_name('test_afw_water_motion_analysis.py')]
    kwargs['extra_sources'] += [Path(__file__).with_name('afw_water_layer_replay.py'),Path(__file__).with_name('test_afw_water_layer_replay.py')]
    kwargs['extra_sources'] += [INPUT/'src/AFWPreviousEyeConstants.h',INPUT/'tests/AFWTemporalEyeTests.cpp']
    kwargs['extra_sources'] += [INPUT/'src/AFWFinishedWaterEvidence.h',Path(__file__).with_name('afw_finished_output.py'),Path(__file__).with_name('test_afw_finished_output.py')]
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'submission-tests.txt',BASE/'captured-background-proof.json',BASE/'output-boundary-tests.txt',BASE/'fixed-water-proof.json',BASE/'water-mask-original.dxbc',BASE/'motion-analysis-tests.txt']
    kwargs['extra_assets'].append(BASE/'layer-replay-tests.txt')
    return _verify(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        storage=read(BASE/f'finished-output-{device}.json')
        assert storage['leasedStorageTested'] and storage['storageExhaustionTested'] and storage['resizeWithLeasesTested']
        assert storage['steadyFrames']==64 and storage['steadyTextureAllocations']==10
        assert storage['waterEvidenceTested'] and storage['waterRefractionEvidenceTested']
        assert storage['sourceTransferTested'] and storage['transferRejectionTested']
        assert storage['transferredFrames']==64 and storage['transferredTextureAllocations']==2 and storage['transferredPlanesPerFrame']==4
    for device in ('hardware','warp'):
        assert read(suite.REGRESSION/f'manifest-{device}.json')['finishedBoundaryPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['finishedTransferPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['finishedWaterEvidencePolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['waterMotionEyePolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['waterRefractionEvidencePolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionPairPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionReferencePolicyTested']
        assert read(BASE/f'ui-{device}/result.json')['nativeSubmissionReferenceTested']
        assert read(BASE/f'ui-{device}/result.json')['submissionRouteTested']
        assert read(BASE/f'ui-{device}/result.json')['submissionRouteShaderInvocations']==0
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionDisplayPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['backgroundPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionHistoryPolicyTested']
        assert read(suite.REGRESSION/f'execution-{device}.json')['nativeSubmitForwardingTested']
        assert read(BASE/f'ui-{device}/result.json')['submissionConsumerTested']
        assert read(suite.REGRESSION/f'execution-{device}.json')['terminalCompletionStateTested']
    assert '\nOK\n' in (BASE/'submission-tests.txt').read_text()
    assert '\nOK\n' in (BASE/'output-boundary-tests.txt').read_text()
    proof=read(BASE/'captured-background-proof.json')
    assert proof['passed'] and proof['binarySHA256']==sha(INPUT/'build/vs/Release/OCUAFWFinishedPlayerTests.exe')
    assert len(proof['results'])==2 and all(r['knownChanged']==0 and r['estimatedPixels']>1000 and r['depthUnchanged'] for r in proof['results'])
    for r in proof['results']:
        assert sha(BASE/'captured-control'/f"{r['frame']}-depth.bin")==sha(BASE/'captured-repair'/f"{r['frame']}-depth.bin")
    assert '\nOK\n' in (BASE/'motion-analysis-tests.txt').read_text()
    assert '\nOK\n' in (BASE/'layer-replay-tests.txt').read_text()
    proof=read(BASE/'fixed-water-proof.json');assert proof['passed']
    assert sha(INPUT/'build/vs/Release/OCUAFWTemporalEyeTests.exe')==proof['binarySHA256']
    assert sha(BASE/'water-mask-original.dxbc')==proof['originalPixelSHA256']
    for c in proof['commands']:
        assert sha(Path(c['report']))==c['sha256']
        assert read(Path(c['report']))['waterCapturedShaderCases']==4
    prior.verify()


def completion_evidence(rows,execution):
    ends={r['frame']:r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')}
    tails=[r for _,r in rows if r.get('event')=='finished_boundary_tail']
    calls=[r for r in execution if r.get('event')=='finished_boundary']
    valid=len(ends)==len(tails)==len(calls)==4
    valid &= {r.get('frame') for r in tails}==set(ends)=={r.get('frame') for r in calls}
    valid &= all(r.get('completionBoundary')=='final_ui_return' for r in ends.values())
    valid &= all(r.get('complete') is True and r.get('writes')==0 and r.get('commands',-1)>=0 and r.get('operations',-1)>=0 for r in tails)
    valid &= all(r.get('sameNativeFrame') is True and r.get('before') is False and
        r.get('stage')=='ISCopyDynamicFetchDisabled' and r.get('phase')==3 for r in calls)
    safe=lambda s:s.get('tracked') is True and s.get('entriesKnown') is True and s.get('activeQueries')==0 and s.get('failed') is False and s.get('uncertain') is False
    valid &= all(safe(r.get('queryState',{})) and r.get('predicated') is False for r in calls)
    return dict(complete=bool(valid),completedFrames=sorted(ends),lateWrites=sum(r.get('writes',0) for r in tails),
        tailCommands=sum(r.get('commands',0) for r in tails),tailOperations=sum(r.get('operations',0) for r in tails))


def submission_observation_evidence(rows):
    rows=list(rows)
    headers=[r for _,r in rows if r.get('event')=='header']
    saved_only=any(r.get('observeSavedSubmissionOnly') is True for r in headers)
    valid=bool(headers) and (not saved_only or all(r.get('observeSavedSubmissionOnly') is True for r in headers))
    saved={(run,r['frame']) for run,r in rows if r.get('event')=='finished_pair_submit_files'}
    events=[(run,r) for run,r in rows if r.get('event')=='finished_pair_submit_eye']
    valid &= len(events)==8
    skipped=set();observed=set()
    for run,r in events:
        key=(run,r.get('frame'));expected=not saved_only or key in saved
        valid &= r.get('observationCopies',True) is expected
        valid &= r.get('copiedBeforeNativeSubmit') is expected and r.get('nativeBoundaryReference') is expected
        if saved_only:
            valid &= r.get('observationTextureAllocations')==(6 if expected else 0)
            valid &= r.get('observationCopyCommands')==((4+2*r.get('eye',-1)) if expected else 0)
        (observed if expected else skipped).add(key)
    if saved_only:valid &= len(saved)==len(observed)==len(skipped)==2
    return dict(complete=bool(valid),savedOnly=saved_only,observedFrames=len(observed),framesWithoutCopies=len(skipped),
        nativeRenderingSuppressed=False,performanceMeasured=False)


def submission_evidence(rows,execution):
    rows=list(rows)
    import hashlib
    events=[(run,r) for run,r in rows if r.get('event')=='finished_pair_submit_eye']
    closed=[(run,r) for run,r in rows if r.get('event')=='finished_pair_submit_closed']
    guards=[r for r in execution if r.get('event')=='finished_pair_submit_guard']
    files=[(run,r) for run,r in rows if r.get('event')=='finished_pair_submit_files']
    pairs={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_pair_files'}
    frames=[r for r in execution if r.get('event')=='frame_begin' and r.get('phase')==3]
    begins={r['frame']:r['control'] for r in frames}
    finals=[r for r in execution if r.get('event')=='finished_boundary']
    controls={r['frame']:r['control'] for r in finals}
    safe=lambda s:s.get('tracked') is True and s.get('entriesKnown') is True and s.get('activeQueries')==0 and s.get('failed') is False and s.get('uncertain') is False
    headers=[r for _,r in rows if r.get('event')=='header']
    good=bool(headers) and all(r.get('submissionPairDisplay') is True and r.get('finishedBackgroundRepair') is True and r.get('submissionHistoryRequired') is True for r in headers)
    readiness=[r for _,r in rows if r.get('event')=='finished_pair_readiness']
    ready={r.get('frame'):r.get('displayReady') for r in readiness}
    good &= len(readiness)==4 and set(ready)==set(begins)
    good &= all(r.get('historyRequired') is True and r.get('displayReady') is (r.get('worldHistory') is True and r.get('playerHistory') is True) for r in readiness)
    # Audit the cold pair without displaying it, then display three primed pairs.
    good &= bool(frames) and ready.get(frames[0]['frame']) is False and sum(v is True for v in ready.values())==3
    good &= len(events)==len(guards)==8 and len(closed)==4 and len(files)==2 and len(frames)==4
    good &= len(finals)==4 and set(controls)==set(begins)
    good &= all(r.get('renderBeginControl')==begins.get(r['frame']) for r in finals)
    expected=[(r['frame'],eye) for r in frames for eye in (0,1)]
    good &= [(r['frame'],r['eye']) for _,r in events]==expected
    good &= [(r['frame'],r['eye']) for r in guards]==expected
    good &= all(safe(r.get('queryState',{})) and r.get('predicated') is False and r.get('control')==controls.get(r['frame']) for r in guards)
    good &= {(run,r['frame']) for run,r in closed}=={(run,r['frame']) for run,r in events}
    good &= all(r.get('complete') is True and r.get('control')==controls.get(r['frame']) for _,r in closed)
    observation=submission_observation_evidence(rows);good &= observation['complete']
    good &= all(r.get('argumentsUnchanged') is (not ready.get(r['frame'])) and r.get('submittedPrivatePair') is ready.get(r['frame']) and r.get('runtimeProjectionMatched') is ready.get(r['frame']) and r.get('nativeResult')==0 and r.get('displayed') is False and r.get('xrProjectionValidated') is False and r.get('control')==controls.get(r['frame']) for _,r in events)
    routes=[r for _,r in rows if r.get('event')=='finished_pair_route']
    published={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_pair'}
    good &= len(routes)==3 and [r.get('frame') for r in routes]==[r['frame'] for r in frames if ready.get(r['frame']) is True]
    for route in routes:
        good &= route.get('ready') is True and route.get('wholePairPinned') is True and route.get('control')==controls.get(route.get('frame'))
        good &= route.get('colorSpace') in (0,1) and route.get('flags')==0
        matched=next((r for (run,f),r in published.items() if f==route.get('frame')), {})
        good &= route.get('expectedFov')==matched.get('fov') and (route.get('width'),route.get('height'))==(matched.get('width'),matched.get('height'))
        a,b=route.get('expectedFov',[]),route.get('runtimeFov',[])
        import math
        good &= len(a)==len(b)==2 and all(len(x)==len(y)==4 and all(math.isfinite(u) and math.isfinite(v) and abs(u-v)<=0.00005 for u,v in zip(x,y)) for x,y in zip(a,b))
    results=[];lastFrame=frames[-1]['frame'] if frames else None
    good &= {(run,r['frame']) for run,r in files}==set(pairs)
    for run,row in files:
        pair=pairs.get((run,row['frame']),{});planes=row.get('planes',[])
        valid=len(planes)==6 and {(p['eye'],p['role']) for p in planes}=={(e,r) for e in (0,1) for r in ('pair','native','native_boundary')}
        valid &= row.get('afterCaptureFrame')==lastFrame and row.get('control')==controls.get(row['frame'])
        valid &= row.get('sourceEye')==pair.get('sourceEye') and row.get('sourceEye') in (0,1)
        valid &= all((p.get('width'),p.get('height'))==(pair.get('width'),pair.get('height')) for p in planes)
        copied=[];native=[];quality=[]
        for eye in (0,1):
            dest=next((p for p in planes if p['eye']==eye and p['role']=='pair'),{})
            original=next((p for p in pair.get('planes',[]) if p['eye']==eye),{})
            ref=next((p for p in planes if p['eye']==eye and p['role']=='native'),{})
            boundary=next((p for p in planes if p['eye']==eye and p['role']=='native_boundary'),{})
            def checked(p):
                path=BASE/'runtime'/run/'submission-frames'/p.get('file','missing')
                return path.is_file() and path.stat().st_size==p.get('bytes')==p.get('width',0)*p.get('height',0)*4 and hashlib.sha256(path.read_bytes()).hexdigest()==p.get('sha256')
            exact=checked(dest) and dest.get('sha256')==original.get('sha256')
            nativeExact=checked(ref) and checked(boundary) and ref.get('sha256')==boundary.get('sha256')
            quality.append(ref.get('sha256')==original.get('sha256'))
            copied.append(exact);native.append(nativeExact);valid &= exact and nativeExact
        good &= valid;results.append(dict(frame=row['frame'],sourceEye=row['sourceEye'],pairExact=copied,nativeReferenceValid=native,privateMatchesNative=quality,complete=bool(valid)))
    return dict(complete=bool(good),frames=len(frames),submissionCalls=len(events),observation=observation,privateSubmissionCalls=sum(r.get('submittedPrivatePair') is True for _,r in events),coldFrames=sum(v is False for v in ready.values()),saved=results,submittedToRuntime=bool(good),runtimeAccepted=bool(good),displayed=False,nativeRenderingSuppressed=False,performanceMeasured=False)


def deploy():
    import contextlib,io
    with contextlib.redirect_stdout(io.StringIO()):
        _deploy()
    receipt=read(BASE/'deployment.json')
    receipt.update(nativeObservation=False,submissionMode='completed_compact_pair',
        nativeRenderingSuppressed=False,continuousProducer=False,offscreenOnly=False)
    write(BASE/'deployment.json',receipt)
    print('V286 armed: bounded compact-pair submission; original CS/backend, full native renderer retained; no performance claim.')


def collect():
    configure();prior.collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    execution=[json.loads(line) for p in (BASE/'runtime').glob('*/execution.jsonl') for line in p.open()]
    result=read(BASE/'selected-eye-report.json');result['sameFrameCompletion']=completion_evidence(rows,execution)
    result['submissionConsumer']=submission_evidence(rows,execution)
    result['storage']=storage_evidence(rows)
    result['waterEvidence']=water_evidence(rows)
    result['waterMotionEye']=water_motion_evidence(rows)
    from afw_water_motion_analysis import analyze
    result['waterMotionAnalysis']=analyze(BASE)
    result['complete'] &= result['sameFrameCompletion']['complete'] and result['submissionConsumer']['complete'] and result['storage']['complete'] and result['waterEvidence']['complete'] and result['waterMotionEye']['complete']
    write(BASE/'selected-eye-report.json',result);print('V286 direct pair submission:',result['complete'])


def test_original_water_shader():
    expected='8e5fe02e6f0681456c22a70cfbc0678f94fa36220d19c932a97664de99738c9a'
    source=Path(read(PRIOR/'known-programs.json')['bytecodeFiles'][expected])
    assert sha(source)==expected
    copy=BASE/'water-mask-original.dxbc';shutil.copyfile(source,copy)
    binary=INPUT/'build/vs/Release/OCUAFWTemporalEyeTests.exe';commands=[]
    for device in ('hardware','warp'):
        report=BASE/f'fixed-water-{device}.json'
        suite.private.invoke([binary,device,suite.owned.NATIVE,report,copy],BASE/f'fixed-water-{device}.txt')
        r=read(report);assert r['passed'] and r['debugWarnings']==0
        assert r['waterFixedEyeCases']==4 and r['waterCapturedShaderCases']==4
        commands.append(dict(report=str(report),sha256=sha(report)))
    write(BASE/'fixed-water-proof.json',dict(passed=True,binarySHA256=sha(binary),originalPixelSHA256=expected,commands=commands))


def water_motion_evidence(rows):
    headers=[r for _,r in rows if r.get('event')=='header']
    frames=[r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    good=bool(headers) and all(r.get('waterMotionEyeAlias') is True for r in headers) and len(frames)==4
    result=[]
    for i,r in enumerate(frames):
        p=r.get('previousEyeConstants',{});bindings=p.get('waterCameraBindings',-1);aliases=p.get('waterCameraAliases',-1)
        valid=(bindings==0 and aliases==0) if i==0 else (bindings>0 and aliases==bindings*2)
        valid &= p.get('failure')==''
        good &= valid;result.append(dict(frame=r.get('frame'),waterCameraBindings=bindings,waterCameraAliases=aliases,complete=bool(valid)))
    return dict(complete=bool(good),frames=result,additionalMaterialDraws=0)


def water_evidence(rows):
    import numpy as np
    from PIL import Image
    ends=[r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    events=[r for _,r in rows if r.get('event')=='finished_water_evidence']
    files=[(run,r) for run,r in rows if r.get('event')=='finished_water_evidence_files']
    headers=[r for _,r in rows if r.get('event')=='header']
    valid=bool(headers) and all(r.get('finishedWaterEvidence') is True and r.get('finishedWaterRefractionEvidence') is True for r in headers)
    valid &= len(events)==4 and len(files)==2 and len(ends)==4
    valid &= [r.get('frame') for r in events]==[r.get('frame') for r in ends]
    summaries=[]
    for i,r in enumerate(events):
        valid &= r.get('eye')==i%2 and r.get('requested') is (i>=2) and r.get('captured') is (i>=2)
        valid &= r.get('source')=='private_material_before_water_blend' and r.get('nativeInputs')==0
        valid &= r.get('renderingChanged') is False and r.get('readbackDeferred') is True
        valid &= r.get('coverageChannel')==2 and r.get('coverageThreshold')==.0001
        valid &= r.get('refractionRequested') is True and r.get('refractionCaptured') is (i>=2)
        valid &= r.get('refractionSource')=='owned_water_material_t1_t7'
        valid &= r.get('diagnosticCopyBytes')==(r.get('width',0)*r.get('height',0)*16 if i>=2 else 0)
    valid &= [(r.get('frame'),r.get('eye')) for _,r in files]==[(r.get('frame'),r.get('eye')) for r in events[2:]]
    for run,r in files:
        ok=r.get('afterCaptureFrame')==(ends[-1]['frame'] if ends else None)
        planes=r.get('planes',[]);ok &= len(planes)==4 and {p.get('plane') for p in planes}=={'coverage','material','refraction','opaque-depth'}
        source=next((e for e in events if e.get('frame')==r.get('frame')), {})
        ok &= all(r.get(k)==source.get(k) for k in ('frame','generation','eye','width','height'))
        decoded={}
        for p in planes:
            path=BASE/'runtime'/run/'water-evidence'/p.get('file','missing')
            good=path.name==p.get('file') and path.is_file()
            good &= (p.get('width'),p.get('height'))==(r.get('width'),r.get('height'))
            good &= p.get('bytes')==r.get('width',0)*r.get('height',0)*4
            good &= p.get('format')=={'coverage':28,'material':26,'refraction':26,'opaque-depth':44}.get(p.get('plane'))
            if good:good &= path.stat().st_size==p['bytes'] and sha(path)==p.get('sha256')
            ok &= good
            if good:decoded[p['plane']]=np.fromfile(path,dtype='u1' if p['plane']=='coverage' else '<u4').reshape((r['height'],r['width'],4) if p['plane']=='coverage' else (r['height'],r['width']))
        summary=dict(frame=r.get('frame'),eye=r.get('eye'),complete=False)
        if len(decoded)==4:
            mask=decoded['coverage'][:,:,2]>0;words=decoded['material']
            finite=(((words>>6)&31)!=31)&(((words>>17)&31)!=31)&(((words>>27)&31)!=31)
            count=int(mask.sum());bad=int((mask&~finite).sum());ok &= count>0 and bad==0
            summary.update(coveredPixels=count,nonfiniteCoveredPixels=bad,refractionCaptured=True)
            preview=BASE/'runtime'/run/'water-evidence'/f"{r['frame']}-eye{r['eye']}-coverage.png"
            Image.fromarray((mask*255).astype('u1')).resize((900,900)).save(preview)
        summary['complete']=bool(ok);valid &= ok;summaries.append(summary)
    return dict(complete=bool(valid),frames=summaries,diagnosticOnly=True,waterQualityFixed=False)


def storage_evidence(rows):
    frames=[r for _,r in rows if r.get('event')=='finished_frame_output']
    headers=[r for _,r in rows if r.get('event')=='header']
    complete=len(frames)==4 and bool(headers) and all(r.get('finishedSourceTransfer') is True for r in headers)
    ids=[];results=[]
    for index,row in enumerate(frames):
        bank=row.get('storageBank');ids.append(bank)
        count=1 if index==0 else 2
        expected=row.get('width',0)*row.get('height',0)*20
        valid=bank is not None and bank>0 and row.get('ready') is True
        valid &= row.get('storageReused') is (index>=2)
        valid &= row.get('storageBanks')==count and row.get('storageTextureAllocations')==count
        valid &= row.get('storageBytes')==expected*count and row.get('snapshotBytes')==expected//5
        valid &= row.get('storageOwnedBytes')==expected//5*count
        valid &= row.get('transferredPlanes')==4 and row.get('transferredBytes')==expected//5*4
        if index==1:valid &= ids[0]!=bank
        if index>=2:valid &= bank==ids[index-2]
        complete &= valid
        results.append(dict(frame=row.get('frame'),bank=bank,reused=row.get('storageReused'),textureAllocations=row.get('storageTextureAllocations'),complete=bool(valid)))
    return dict(complete=bool(complete),frames=results,steadyStateAllocations=0 if complete else None,
        copiesEliminated=4 if complete else None,nativeRenderingSuppressed=False,performanceMeasured=False)


prior.configure=configure;prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'))
    action=p.parse_args().action
    if action in ('verify','collect','deploy'):globals()[action]()
    else:getattr(suite,action)()
