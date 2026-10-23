"""V239: separate inherited HDR inputs from forward-producer correctness."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys

import afw_forward_materials as previous
import afw_menu_ui as menu
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v239-forward-controls'
PRIOR=BASE.parent/'v238-forward-materials'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def accept_menu(expected,rows,capture_complete,world_evidence_complete):
    """Same exact UI/depth/post checks; identify all five auxiliary owners."""
    groups={n:{} for n in ('owned_ui_end','native_coordinate_depth_end','owned_depth_consumers_end','depth_stream_end','frame_end')}
    duplicates=[]
    for run,r in rows:
        name=r.get('event');key=(run,r.get('frame'))
        if name not in groups or key not in expected:continue
        if key in groups[name]:duplicates.append(dict(event=name,run=run,frame=key[1]))
        groups[name][key]=r
    valid=(capture_complete and world_evidence_complete and len(expected)==2 and not duplicates and
           all(set(values)==set(expected) for values in groups.values()))
    results=[]
    for key,e in sorted(expected.items()):
        ui=groups['owned_ui_end'].get(key,{});depth=groups['native_coordinate_depth_end'].get(key,{})
        consumers=groups['owned_depth_consumers_end'].get(key,{})
        stream=groups['depth_stream_end'].get(key,{}).get('report',{});end=groups['frame_end'].get(key,{})
        producer=ui.get('owner',{});d=depth.get('report',{});posts=stream.get('postEvents',[])
        actual_posts=dict(Counter(p.get('pass') for p in posts))
        seeds=[b.get('input',{}) for image in stream.get('nativeSeedAudit',{}).get('images',[]) for b in image.get('bindings',[])]
        visible=all(r.get('comparison',{}).get('nativeContent',{}).get('visible') is True and
                    r['comparison']['nativeContent'].get('litPixels',0)>0 for r in ui.get('results',[]))
        auxiliaries=stream.get('auxiliaryColorTargets',[])
        passed=(e.get('unknownWriters')==0 and
            ui.get('phase')==end.get('phase')==end.get('colorPhase')==4 and end.get('colorFrame') is True and
            ui.get('producerDraws')==ui.get('depthDraws')==producer.get('draws')==e['producers']>0 and
            ui.get('consumerReads')==e['readers']>0 and menu.exact_eyes(ui) and visible and
            producer.get('failure')=='' and producer.get('nativeColorSeeds')==ui.get('nativeColorSeeds')==0 and
            not any(s.get('kind')==0 and s.get('target')==14 for s in seeds) and
            menu.exact_eyes(depth) and menu.exact_eyes(consumers) and d.get('ready') is True and d.get('failure')=='' and
            d.get('nativeDepthImports')==0 and stream.get('ownedMainDepth') is True and stream.get('mainValid') is True and
            stream.get('ownedDepthFailed') is False and stream.get('failures')=={} and
            stream.get('auxiliaryColorCount')==len(auxiliaries)==5 and set(auxiliaries)=={4,5,14,18,85} and
            stream.get('fullscreenDraws')==sum(e['posts'].values())>0 and actual_posts==e['posts'] and
            e['posts'].get('ui_composite')==1 and all(p.get('success') is True for p in posts))
        valid &= passed
        results.append(dict(run=key[0],frame=key[1],passed=bool(passed),expected=e,ui=ui,depth=depth,
                            consumers=consumers,stream=stream,remainingNativeInputs=seeds))
    if results:valid &= not results[-1]['remainingNativeInputs']
    return dict(complete=bool(valid),frames=results,duplicateEvents=duplicates,captureComplete=bool(capture_complete),
                priorWorldComplete=bool(world_evidence_complete),visibleUIRequired=True,performanceMeasured=False,wholePipelineReady=False)


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure();menu.accept_menu=accept_menu
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=239;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeForwardMatchedAudit'}
    engine.CHANGED={'AFWNativeCoordinateMaterials.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h',
                    'AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeForwardMatchedAudit']=True
    job['candidateDefinition']='V239 forward diagnostic: original stereo control and single-camera draws start from identical owned colors; preserve actual native HDR difference and identify all auxiliary owners'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('forward-materials-report.json','menu-ui-report.json','scene-job.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    boundaries=[]
    for run,r in events(PRIOR):
        if r.get('event')=='connected_post' and r.get('pass') in ('fog_reflections','water_blend'):
            boundaries.append(dict(run=run,frame=r['frame'],stage=r['pass'],pixels=[dict(eye=x['eye'],
                changedPixels=x.get('comparison',{}).get('changedPixels')) for x in r['results'] if x.get('output')==0]))
        elif r.get('event')=='native_forward_materials_end':
            boundaries.append(dict(run=run,frame=r['frame'],stage='forward_export',pixels=[dict(eye=x['eye'],
                changedPixels=x.get('comparison',{}).get('changedPixels')) for x in r['results'] if x.get('target')==1]))
    write(BASE/'v238-forward-failure.json',dict(complete=False,boundaries=boundaries,
        reason='Actual native HDR differs; velocity, alpha, depth and forward routing pass. The old menu validator also expects four auxiliaries instead of five.',
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'forward-control-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_forward_controls.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'forward-control-tests.json',dict(passed=True,testCases=12))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['matchedForwardAuditTested']
        assert read(BASE/f'manifest-{device}.json')['matchedForwardPolicyTested']
    assert read(BASE/'forward-control-tests.json')==dict(passed=True,testCases=12)
    assert read(BASE/'scene-job.json')['nativeForwardMatchedAudit'] is True
    proof=BASE/'v238-forward-failure.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_forward_controls.py'),proof,BASE/'forward-control-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V239 verified: actual HDR differences preserved, matched-color stereo control isolated from production, five auxiliary identities checked.')


def expected_controls(folder):
    result={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        resources={};hdr={}
        def records():
            for line in file.open():
                r=json.loads(line)
                if r.get('event')=='resource':resources[r['id']]=r
                elif r.get('event')=='native_targets':
                    target=next(s['resource'] for s in r['slots'] if s['kind']==0 and s['target']==1)
                    d=resources[target];hdr[file.parent.name,r['frame']]=(d['width']*d['height']*4,d['format'])
                yield r
        rows=previous.census(records(),file.parent.name)
        for key,e in rows.items():e['hdrBytes'],e['hdrFormat']=hdr[key]
        result.update(rows)
    return result


def accept_controls(atlas,pipeline_complete,rows,expected):
    rows=list(rows);base=previous.accept_forward(atlas,pipeline_complete,rows,expected)
    base_frames={(r['run'],r['frame']):r for r in base['frames']}
    owners={};duplicate=False
    for run,r in rows:
        key=(run,r.get('frame'))
        if key not in base_frames or r.get('event')!='native_forward_materials_end':continue
        duplicate |= key in owners;owners[key]=r
    valid=atlas.get('complete') is True and pipeline_complete and len(base_frames)==2 and set(owners)==set(base_frames) and not duplicate
    totals={};result=[]
    for key,b in sorted(base_frames.items()):
        r=owners.get(key,{});e=expected.get(key,{});draws=e.get('draws',0);o=r.get('owner',{})
        need=2*e.get('bytes',0)+4*e.get('hdrBytes',0);totals[key[0]]=totals.get(key[0],0)+need
        matched=r.get('matchedHDRResults',[]);initial=r.get('initialHDRResults',[]);actual=r.get('results',[])
        pair=lambda values:len(values)==2 and {x.get('eye') for x in values}=={0,1} and all(x.get('comparison',{}).get('available') is True for x in values)
        control=(b['ownershipPassed'] and e.get('hdrFormat')==26 and r.get('matchedStartingColors') is True and
            o.get('matchedAuditDraws')==draws>0 and o.get('auditNativeDepthCopies',0)>0 and pair(matched) and pair(initial) and
            all(x.get('drawsAtCapture')==draws and x['comparison'].get('changedBytes')==0 for x in matched) and
            r.get('readbackBudgetAvailable') is True and r.get('auditReadbackBytes')==need and
            r.get('auditReadbackTotal')==totals[key[0]]<=2*1024**3)
        coverage=(r.get('referenceBoundary')=='last_forward_export_per_target' and len(actual)==6 and
            {(x.get('target'),x.get('eye')) for x in actual}=={(t,i) for t in (1,3,85) for i in (0,1)} and
            all(x.get('drawsAtCapture')==draws and x.get('comparison',{}).get('available') is True for x in actual) and
            all(x['comparison'].get('changedBytes')==0 for x in actual if x['target']!=1))
        valid &= control and coverage
        result.append(dict(run=key[0],frame=key[1],matchedForwardExact=bool(control),nativeAuxiliaryOutputsExact=bool(coverage),
            nativeHDRExact=all(x['comparison'].get('changedBytes')==0 for x in actual if x['target']==1) and len(actual)==6,
            initialHDR=initial,matchedHDR=matched,nativeHDR=[x for x in actual if x['target']==1],
            expected=e,owner=o,auditReadbackBytes=r.get('auditReadbackBytes')))
    return dict(complete=bool(valid),phase='forward_producer_isolation',frames=result,
        wholePipelineReady=False,performanceMeasured=False,
        note='Complete qualifies the forward producer with matched starting colors. Actual native HDR differences remain reported separately and are not accepted as full-pipeline correctness.')


def collect():
    configure();previous.collect()
    result=accept_controls(read(BASE/'shared-material-atlas-report.json'),read(BASE/'readonly-depth-batch-report.json')['complete'],events(BASE),expected_controls(BASE))
    write(BASE/'forward-controls-report.json',result)
    print('V239 matched forward producer complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V239 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
