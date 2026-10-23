"""V240: batch matched-input water-material and water-blend controls."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_forward_controls as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v240-native-water-controls'
PRIOR=BASE.parent/'v239-forward-controls'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
WATER={'040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681',
       'c742f2f303a5cf8aa7c5a1f56dd565958a1d5533018f5165b5e51dd4083a4d73'}
BLEND='f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6'


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=240;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeWaterMatchedAudit'}
    engine.CHANGED={'AFWNativeWaterControl.h','AFWNativeWaterControlTests.h','AFWCompactWaterInputs.h',
        'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeWaterMatchedAudit']=True
    job['candidateDefinition']='V240 batch: original stereo water shaders receive reconstructed owned inputs and independent destinations; separately compare water material and temporal blend, preserving all actual native HDR differences'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('forward-controls-report.json','scene-job.json','shared-material-atlas-report.json','readonly-depth-batch-report.json')]
    assert all(read(p)['complete'] for p in files if p.name!='scene-job.json')
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v239-forward-proof.json',dict(complete=True,scope='matched-input forward producer only',
        nativeHDRExact=False,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'water-control-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_water_controls.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'water-control-tests.json',dict(passed=True,testCases=10))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['matchedWaterAuditTested']
        assert read(BASE/f'manifest-{device}.json')['matchedWaterPolicyTested']
    assert read(BASE/'water-control-tests.json')==dict(passed=True,testCases=10)
    assert read(BASE/'scene-job.json')['nativeWaterMatchedAudit'] is True
    proof=BASE/'v239-forward-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_water_controls.py'),proof,BASE/'water-control-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V240 verified: isolated original-shader controls for water shading and blending; odd-width eye overlap is preserved separately.')


def census(records,run):
    resources={};states={};frames={}
    for r in records:
        event=r.get('event');key=run,r.get('frame')
        if event=='resource':resources[r['id']]=r
        elif event=='state':states[r['id']]=r
        elif event=='native_targets':
            ids={(s['kind'],s['target']):s['resource'] for s in r['slots']}
            if (0,88) in ids:
                d=resources[ids[0,88]]
                frames[key]=dict(water=ids[0,88],pixels=d['width']*d['height'],
                    water_material=dict(draws=0,programs={}),water_blend=dict(draws=0,programs={}))
        elif event=='command' and key in frames:
            s=states[r['state']];p=(s.get('ps') or {}).get('sha256');f=frames[key]
            label='water_material' if p in WATER else 'water_blend' if p==BLEND else None
            if label and (label=='water_blend' or any((v or {}).get('resource')==f['water'] for v in s.get('outputs',[]))):
                item=f[label];item['draws']+=1;item['programs'][p]=item['programs'].get(p,0)+1
    return {k:v for k,v in frames.items() if v['water_blend']['draws']}


def expected(folder):
    values={}
    selected={(run,r.get('frame')) for run,r in events(folder) if r.get('event')=='frame_end' and
        r.get('colorFrame') is True and r.get('colorPhase')==4}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        with path.open() as source:
            values.update(census((json.loads(line) for line in source),path.parent.name))
    return {k:v for k,v in values.items() if k in selected}


def accept(rows,expected,forward_complete):
    actual={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_water_control_end' and key in expected:
            duplicate|=key in actual;actual[key]=r
    complete=forward_complete and len(expected)==2 and set(actual)==set(expected) and not duplicate
    frames=[]
    for key,e in sorted(expected.items()):
        row=actual.get(key,{});report=row.get('report',{});stages=row.get('results',[])
        by_name={s.get('stage'):s for s in stages};stage_results=[]
        good=len(stages)==2 and set(by_name)=={'water_material','water_blend'}
        for name,n in (('water_material',1),('water_blend',2)):
            s=by_name.get(name,{});values=s.get('results',[])
            coverage=(s.get('captured') is True and s.get('draws')==e[name]['draws']>0 and s.get('referenceDraws')==2*e[name]['draws'] and s.get('programs')==e[name]['programs'] and
                len(values)==2*n and {(v.get('eye'),v.get('output')) for v in values}=={(i,j) for i in (0,1) for j in range(n)} and
                all(v.get('available') is True and v.get('comparison',{}).get('available') is True for v in values))
            good &= coverage
            stage_results.append(dict(stage=name,coverage=bool(coverage),exact=bool(coverage and all(v['comparison'].get('changedBytes')==0 for v in values)),
                draws=s.get('draws'),comparisons=values))
        need=e['pixels']*32
        good &= (report.get('failure')=='' and report.get('nativeColorSeeds')==0 and report.get('referenceUsedByProduction') is False and
            report.get('imageCopies',0)>0 and report.get('depthCopies',0)>0 and report.get('readbackBytes')==need<=report.get('readbackBudget',0) and
            0<report.get('allocatedBytes',0)<=report.get('memoryBudget',0))
        complete &= good
        frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=stage_results,report=report))
    return dict(complete=bool(complete),phase='water_matched_input_diagnostics',frames=frames,
        exact=bool(complete and all(s['exact'] for f in frames for s in f['stages'])),
        forwardIsolationComplete=bool(forward_complete),wholePipelineReady=False,performanceMeasured=False,
        note='Complete means both diagnostics covered every observed draw. Exact separately reports original-shader agreement on identical owned inputs; actual-native HDR comparisons are unchanged.')


def collect():
    configure();previous.collect()
    result=accept(events(BASE),expected(BASE),read(BASE/'forward-controls-report.json')['complete'])
    write(BASE/'native-water-controls-report.json',result)
    print('V240 water control coverage:',result['complete'],'matched inputs exact:',result['exact'])


def deploy():
    configure();previous.deploy();print('V240 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
