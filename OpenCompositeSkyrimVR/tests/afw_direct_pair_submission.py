"""V279: submit the completed compact physical-eye pair through the original compositor."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_finished_pair as prior
from verify_afw_compact_boundaries import ROOT, INPUT

suite=prior.suite
BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v279-direct-pair-submission'
PRIOR=BASE.parent/'v278-native-submission-reference'
read,write=prior.read,prior.write
_configure=prior.configure
_test_ui=prior.test_ui
_verify=prior._verify
_deploy=suite.deploy


def configure():
    prior.BASE=BASE;prior.PRIOR=PRIOR
    _configure();suite.REGRESSION=BASE.parent/'v279-regression'
    suite.CHANGED |= {'Main.cpp','AFWCompactSceneTrial.h','AFWNativeExecutionCapture.h','AFWNativeExecutionTests.cpp','AFWCompactManifestTests.cpp','AFWFinishedUITests.cpp','AFWFinishedBoundary.h','AFWFinishedPairConsumer.h','AFWFinishedPairRoute.h'}
    suite.owned.capture.VERSION=279;suite.owned.capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'selected-eye-report.json')['complete']
    job=read(PRIOR/'scene-job.json');job.update(finishAtUIReturn=True,submissionPairProbe=True,submissionBoundaryReference=True,submissionPairDisplay=True,
        finishedPlayerPrograms=read(BASE/'shaders/programs.json'),finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        candidateDefinition='V279 direct compact pair submission at the completed frame boundary; both eye projections verified against runtime; full native companion remains, no performance claim')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def test_ui():
    _test_ui()
    with (BASE/'submission-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_direct_pair_submission.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'finishAtUIReturn','submissionPairProbe','submissionBoundaryReference','submissionPairDisplay'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[
        Path(__file__),Path(__file__).with_name('test_afw_direct_pair_submission.py'),INPUT/'src/AFWFinishedBoundary.h',INPUT/'src/AFWFinishedPairConsumer.h',INPUT/'src/AFWSubmitSlotHook.h',INPUT/'src/AFWFinishedPairRoute.h']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'submission-tests.txt']
    return _verify(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        assert read(suite.REGRESSION/f'manifest-{device}.json')['finishedBoundaryPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionPairPolicyTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionReferencePolicyTested']
        assert read(BASE/f'ui-{device}/result.json')['nativeSubmissionReferenceTested']
        assert read(BASE/f'ui-{device}/result.json')['submissionRouteTested']
        assert read(BASE/f'ui-{device}/result.json')['submissionRouteShaderInvocations']==0
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionDisplayPolicyTested']
        assert read(suite.REGRESSION/f'execution-{device}.json')['nativeSubmitForwardingTested']
        assert read(BASE/f'ui-{device}/result.json')['submissionConsumerTested']
        assert read(suite.REGRESSION/f'execution-{device}.json')['terminalCompletionStateTested']
    assert '\nOK\n' in (BASE/'submission-tests.txt').read_text()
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


def submission_evidence(rows,execution):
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
    good=bool(headers) and all(r.get('submissionPairDisplay') is True for r in headers)
    good &= len(events)==len(guards)==8 and len(closed)==4 and len(files)==2 and len(frames)==4
    good &= len(finals)==4 and set(controls)==set(begins)
    good &= all(r.get('renderBeginControl')==begins.get(r['frame']) for r in finals)
    expected=[(r['frame'],eye) for r in frames for eye in (0,1)]
    good &= [(r['frame'],r['eye']) for _,r in events]==expected
    good &= [(r['frame'],r['eye']) for r in guards]==expected
    good &= all(safe(r.get('queryState',{})) and r.get('predicated') is False and r.get('control')==controls.get(r['frame']) for r in guards)
    good &= {(run,r['frame']) for run,r in closed}=={(run,r['frame']) for run,r in events}
    good &= all(r.get('complete') is True and r.get('control')==controls.get(r['frame']) for _,r in closed)
    good &= all(r.get('copiedBeforeNativeSubmit') is True and r.get('nativeBoundaryReference') is True and r.get('argumentsUnchanged') is False and r.get('submittedPrivatePair') is True and r.get('runtimeProjectionMatched') is True and r.get('nativeResult')==0 and r.get('displayed') is False and r.get('xrProjectionValidated') is False and r.get('control')==controls.get(r['frame']) for _,r in events)
    routes=[r for _,r in rows if r.get('event')=='finished_pair_route']
    published={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_pair'}
    good &= len(routes)==4 and [r.get('frame') for r in routes]==[r['frame'] for r in frames]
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
    return dict(complete=bool(good),frames=len(frames),submissionCalls=len(events),saved=results,submittedToRuntime=bool(good),runtimeAccepted=bool(good),displayed=False,nativeRenderingSuppressed=False,performanceMeasured=False)


def deploy():
    import contextlib,io
    with contextlib.redirect_stdout(io.StringIO()):
        _deploy()
    receipt=read(BASE/'deployment.json')
    receipt.update(nativeObservation=False,submissionMode='completed_compact_pair',
        nativeRenderingSuppressed=False,continuousProducer=False,offscreenOnly=False)
    write(BASE/'deployment.json',receipt)
    print('V279 armed: bounded compact-pair submission; original CS/backend, full native renderer retained; no performance claim.')


def collect():
    configure();prior.collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    execution=[json.loads(line) for p in (BASE/'runtime').glob('*/execution.jsonl') for line in p.open()]
    result=read(BASE/'selected-eye-report.json');result['sameFrameCompletion']=completion_evidence(rows,execution)
    result['submissionConsumer']=submission_evidence(rows,execution)
    result['complete'] &= result['sameFrameCompletion']['complete'] and result['submissionConsumer']['complete']
    write(BASE/'selected-eye-report.json',result);print('V279 direct pair submission:',result['complete'])


prior.configure=configure;prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'))
    action=p.parse_args().action
    if action in ('verify','collect','deploy'):globals()[action]()
    else:getattr(suite,action)()
