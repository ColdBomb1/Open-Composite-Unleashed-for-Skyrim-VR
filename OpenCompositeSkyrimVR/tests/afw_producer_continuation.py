"""V293: continue the protected producer beyond the four command-capture frames."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys

import afw_submission_observation as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v293-producer-continuation'
PRIOR=BASE.parent/'v292-submission-observation'
COUNT=8
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v293-regression'
    suite.owned.capture.VERSION=293;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWProducerContinuation.h','AFWNativeExecutionCapture.h','AFWNativeExecutionTests.cpp',
        'AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp'}


def prepare():
    job=_prepare();job['producerContinuationFrames']=COUNT
    job['candidateDefinition']='V293 eight protected producer frames after the four saved-capture frames, without command snapshots or image captures; native rendering retained; no performance claim'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    with (BASE/'producer-continuation-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_producer_continuation.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'producerContinuationFrames'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_producer_continuation.py'),
        INPUT/'src/AFWProducerContinuation.h',INPUT/'src/AFWNativeExecutionCapture.h',INPUT/'tests/AFWNativeExecutionTests.cpp']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'producer-continuation-tests.txt']
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        assert read(suite.REGRESSION/f'manifest-{device}.json')['producerContinuationPolicyTested']
        assert read(suite.REGRESSION/f'execution-{device}.json')['producerContinuationScheduleTested']
    assert '\nOK\n' in (BASE/'producer-continuation-tests.txt').read_text()
    _verify()


def continuation_evidence(rows, execution, anchor, extent, count=COUNT, anchor_eye=1):
    """Every extra pair must have live history, exact submission and no capture work."""
    rows,execution=list(rows),list(execution)
    try:
        headers=[r for r in rows if r.get('event')=='header']
        assert len(headers)==1 and headers[0]['frames']==count
        assert headers[0]['nativeExtent']==extent and headers[0]['nativeRenderingSuppressed'] is False
        assert headers[0]['commandCapture'] is False and headers[0]['imageCapture'] is False
        frames=[r['frame'] for r in rows if r.get('event')=='frame_end']
        assert frames==[(anchor+i+1)&0xffffffff for i in range(count)]
        by_event={}
        for r in rows:
            by_event.setdefault(r.get('event'),[]).append(r)
        def one(event, frame):
            found=[r for r in by_event.get(event,[]) if r.get('frame')==frame]
            assert len(found)==1,(event,frame)
            return found[0]
        summaries=[r for r in execution if r.get('event')=='summary']
        assert len(summaries)==1
        summary=summaries[0]
        assert summary['reason']=='complete' and summary['failed'] is False
        assert summary['producerContinuationFrames']==summary['producerContinuationLimit']==count
        begins=[r for r in execution if r.get('event')=='producer_frame_begin']
        ends=[r for r in execution if r.get('event')=='producer_frame_end']
        assert [r['frame'] for r in begins]==[r['frame'] for r in ends]==frames
        assert summary['producerContinuationCommands']==sum(r['commands'] for r in ends)
        assert summary['producerContinuationOperations']==sum(r['resourceOperations'] for r in ends)
        assert not any(r.get('frame') in frames and r.get('event') in ('command','resource_operation','frame_begin','frame_end') for r in execution)
        assert not any(r.get('event','').endswith('_files') for r in rows)
        result=[]
        previous_eye=anchor_eye
        for frame,begin,end in zip(frames,begins,ends):
            assert begin['commandCapture'] is False and begin['cpuSnapshotPersistence'] is False
            assert end['phase']==begin['phase']==3 and end['commandCapture'] is False
            assert end['commands']>0 and end['resourceOperations']>0
            assert all(end[k]==0 for k in ('cpuSnapshotBytes','cpuSnapshotHashes','stateSnapshotHashes','stateSnapshots','commandSnapshots'))
            finish=one('frame_end',frame);output=one('finished_frame_output',frame)
            eye=output['eye'];assert eye in (0,1) and eye==1-previous_eye
            previous_eye=eye
            assert finish['producerContinuation'] is True and finish['colorFrame'] is True
            assert finish['completionBoundary']=='final_ui_return' and finish['activeEyeMask']==1<<eye
            assert finish['frameReadbackBytes']==finish['sampleReadbackBytes']==finish['forwardAuditReadbackBytes']==0
            query=finish['queryState']
            assert query['tracked'] is True and query['entriesKnown'] is True and query['activeQueries']==0
            assert query['failed'] is False and query['uncertain'] is False
            assert output['failure']=='' and output['ready'] is True and output['filesPending'] is False
            assert [output['width']*2,output['height']]==extent
            for event in ('finished_frame_warp','finished_frame_player','finished_frame_ui','finished_frame_pair'):
                r=one(event,frame)
                assert r['ready'] is True and r['filesPending'] is False and r['nativeTargetInputs']==0
                assert r['sourceEye']==eye and r['targetEye']==1-eye
                assert [r['width']*2,r['height']]==extent and r['generation']==output['generation']
            warp=one('finished_frame_warp',frame);player=one('finished_frame_player',frame)
            assert warp['historyUsed'] is True and player['historyUsed'] is True
            assert warp['postProcessingAfterWarp'] is False and player['postProcessingAfterWarp'] is False
            ready=one('finished_pair_readiness',frame)
            assert ready['historyRequired'] is True and ready['worldHistory'] is True and ready['playerHistory'] is True and ready['displayReady'] is True
            pair=one('finished_frame_pair',frame);route=one('finished_pair_route',frame)
            assert route['ready'] is True and route['wholePairPinned'] is True and route['expectedFov']==pair['fov']
            assert route['colorSpace'] in (0,1) and route['flags']==0
            assert [route['width']*2,route['height']]==extent
            assert len(route['expectedFov'])==len(route['runtimeFov'])==2
            for a,b in zip(route['expectedFov'],route['runtimeFov']):
                assert len(a)==len(b)==4 and all(math.isfinite(x) and math.isfinite(y) and abs(x-y)<=.00005 for x,y in zip(a,b))
            submits=[r for r in by_event.get('finished_pair_submit_eye',[]) if r.get('frame')==frame]
            assert [r['eye'] for r in submits]==[0,1]
            for r in submits:
                assert r['control']==route['control'] and r['sourceEye']==eye and r['nativeResult']==0
                assert r['submittedPrivatePair'] is True and r['runtimeProjectionMatched'] is True
                assert r['argumentsUnchanged'] is False and r['observationCopies'] is False
                assert r['observationTextureAllocations']==r['observationCopyCommands']==0
            closed=one('finished_pair_submit_closed',frame)
            assert closed['complete'] is True and closed['control']==route['control']
            tail=one('finished_boundary_tail',frame)
            assert tail['complete'] is True and tail['writes']==0
            depth=one('depth_stream_end',frame)['report']
            assert depth['ownedDepthFailed'] is False and not depth['failures'] and not depth['allocationFailure']
            assert depth['producerStorage']['enabled'] is True and depth['producerStorage']['rejections']==0
            assert depth['producerPrograms']['enabled'] is True and depth['producerPrograms']['evictions']==0
            for name,leases in (('alphaHistory',1),('exposureHistory',1),('volumetricHistory',2),('waterHistory',1)):
                history=depth[name]
                assert history['frame']==frame and history['previousFrame']==(frame-1)&0xffffffff
                assert history['ready'] is True and history['committed'] is True and history['storageLeases']==leases
                assert history['activeEyeMask']==1<<eye and history['sourceEye']==1-eye
            result.append(dict(frame=frame,sourceEye=eye,commands=end['commands'],operations=end['resourceOperations']))
        return dict(complete=True,frames=result,commandSnapshots=0,imageCaptures=0,
            continuousProducer=False,nativeRenderingSuppressed=False,performanceMeasured=False)
    except (AssertionError,KeyError,TypeError,ValueError) as error:
        return dict(complete=False,reason=str(error),continuousProducer=False,nativeRenderingSuppressed=False,performanceMeasured=False)


def collect():
    configure();_collect()
    job=read(BASE/'scene-job.json')
    reports=[]
    for folder in sorted((BASE/'runtime').iterdir()):
        if not folder.is_dir():continue
        def records(name):return [json.loads(line) for line in (folder/name).open()]
        captured=records('compact-scene.jsonl')
        frames=[r['frame'] for r in captured if r.get('event')=='frame_end' and r.get('colorFrame')]
        pairs=[r for r in captured if r.get('event')=='finished_frame_pair']
        path=folder/'producer-continuation.jsonl'
        reports.append(continuation_evidence(records(path.name) if path.is_file() else [],records('execution.jsonl'),
            frames[-1] if frames else None,[job['width'],job['height']],anchor_eye=pairs[-1]['sourceEye'] if pairs else None))
    result=read(BASE/'selected-eye-report.json');result['producerContinuation']=reports
    result['complete'] &= len(reports)==1 and all(r['complete'] for r in reports)
    write(BASE/'selected-eye-report.json',result);print('V293 producer continuation:',result['complete'])


def deploy():
    _deploy();print('V293 armed: four diagnostic frames followed by eight producer frames without command/image capture; full native renderer retained.')


chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',
            'OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','OCUAFWCompactStereoInstanceTests','--parallel','4'],BASE/'water-build.txt')
        previous.water_proof.old.tests();previous.water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
