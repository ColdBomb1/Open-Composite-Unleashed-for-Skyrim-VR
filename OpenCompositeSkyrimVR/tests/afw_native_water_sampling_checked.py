"""V242 collector compatibility: validate V241 native water routing without obsolete raster counters."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_native_water_controls as previous
import afw_native_water_raster as legacy
import afw_partial_water_revision as partial
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v241-native-water-sampling'
PRIOR=BASE.parent/'v240-native-water-controls'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def water_acceptance(rows):
    """Require the new producer directly; never rewrite old raster counters."""
    valid=len(rows)==2
    for r in rows:
        d=r['report'];w=d['waterMaterials'];p=d.get('nativeWaterSampling',{});report=p.get('report',{})
        stages={x['stage']:x for x in p.get('stages',[])}
        valid &= (p.get('enabled') is True and report.get('diagnostic') is False and report.get('oneCameraPerDraw') is True and
            report.get('failure')=='' and report.get('nativeColorSeeds')==0 and report.get('referenceUsedByProduction') is False and
            report.get('depthCopies')==0 and d['nativeWaterRaster']['draws']==0 and set(stages)=={'water_material','water_blend'} and
            stages.get('water_material',{}).get('draws')==w['draws']>0 and stages.get('water_material',{}).get('exports')==1 and
            stages.get('water_blend',{}).get('draws')==1 and stages.get('water_blend',{}).get('exports')==1 and
            not d['failures'] and d['fullscreenDraws']==17 and len(w['filteredCoverage'])>=2 and
            {x['eye'] for x in w['filteredCoverage']}=={0,1} and all(x['certified'] for x in w['filteredCoverage']))
        valid &= all(x.get('cameraDraws')==2*x['draws'] and x.get('referenceDraws')==0 for x in stages.values())
    return bool(valid)


def accept_partial_water(cache,events):
    expected={(r['run'],r['frame']) for r in cache.get('frames',[])}
    rows={};duplicate=False
    for run,r in events:
        key=run,r.get('frame')
        if r.get('event')=='depth_stream_end' and key in expected:
            duplicate|=key in rows;rows[key]=r
    valid=cache.get('complete') is True and len(expected)==2 and set(rows)==expected and not duplicate and water_acceptance(list(rows.values()))
    frames=[]
    for key,r in rows.items():
        w=r['report'].get('waterMaterials',{});coverage=w.get('filteredCoverage',[])
        passed=(w.get('enabled') is True and w.get('failed') is False and w.get('draws',0)>0 and
            w.get('blendConnected') is True and w.get('blendSourceConnected') is True and
            len(coverage)==2 and {x.get('eye') for x in coverage}=={0,1} and
            all(x.get('available') is True and x.get('certified') is True and x.get('undefinedFilteredSamples')==0 and
                x.get('fullImageValidity') is False for x in coverage))
        valid &= passed
        frames.append(dict(run=key[0],frame=key[1],passed=bool(passed),water=w,
            nativeRaster=r['report'].get('nativeWaterRaster',{}),nativeSampling=r['report'].get('nativeWaterSampling',{})))
    return dict(complete=bool(valid),seedCacheComplete=cache.get('complete') is True,frames=frames,
        performanceMeasured=False,wholePipelineReady=False)


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure();legacy.water_acceptance=water_acceptance;partial.accept_water=accept_partial_water
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=241;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeWaterSampling'}
    engine.CHANGED={'AFWNativeWaterControl.h','AFWNativeWaterControlTests.h','AFWCompactDepthStream.h',
        'AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeWaterSampling']=True
    job['candidateDefinition']='V241 one-camera water geometry and per-eye blend retain original pixel shaders/native coordinates with independently owned inputs and private outputs; separate original-stereo controls test exactness'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('native-water-controls-report.json','forward-controls-report.json','scene-job.json')]
    assert read(files[0])['complete'] and not read(files[0])['exact'] and read(files[1])['complete']
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v240-water-evidence.json',dict(complete=True,waterExact=False,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'water-sampling-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_water_sampling_checked.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'water-sampling-tests.json',dict(passed=True,testCases=10))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['nativeWaterSamplingTested']
        assert read(BASE/f'manifest-{device}.json')['nativeWaterSamplingPolicyTested']
    assert read(BASE/'water-sampling-tests.json')==dict(passed=True,testCases=10)
    assert read(BASE/'scene-job.json')['nativeWaterSampling'] is True
    proof=BASE/'v240-water-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_water_sampling_checked.py'),proof,BASE/'water-sampling-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V241 verified: one-camera native sampling, isolated controls, borrowed owned depth and boundary-only exports.')


def expected_instances(folder,selected):
    result={k:0 for k in selected}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={}
        with path.open() as source:
            for line in source:
                r=json.loads(line)
                if r.get('event')=='state':states[r['id']]=r
                elif r.get('event')=='command' and (key:=(path.parent.name,r.get('frame'))) in result:
                    s=states[r['state']]
                    if (s.get('ps') or {}).get('sha256') in previous.WATER:result[key]+=r.get('instances',0)
    return result


def accept(control,rows,expected,instances):
    actual={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_water_control_end' and key in expected:
            duplicate |= key in actual;actual[key]=r
    complete=control.get('complete') is True and control.get('exact') is True and len(expected)==2 and set(actual)==set(expected) and not duplicate
    frames=[]
    for key,e in sorted(expected.items()):
        p=actual.get(key,{}).get('producer',{});r=p.get('report',{});stages=p.get('stages',[]);by_name={s.get('stage'):s for s in stages}
        valid=(p.get('enabled') is True and r.get('failure')=='' and r.get('diagnostic') is False and r.get('oneCameraPerDraw') is True and
            r.get('referenceUsedByProduction') is False and r.get('nativeColorSeeds')==0 and r.get('depthCopies')==0 and r.get('readbackBytes')==0 and
            0<r.get('allocatedBytes',0)<=r.get('memoryBudget',0) and p.get('cameraInstances')==instances.get(key,0)>0 and
            len(stages)==2 and set(by_name)=={'water_material','water_blend'})
        for name in ('water_material','water_blend'):
            s=by_name.get(name,{})
            valid &= (s.get('draws')==e[name]['draws'] and s.get('cameraDraws')==2*e[name]['draws'] and s.get('referenceDraws')==0 and
                s.get('exports')==1 and s.get('programs')==e[name]['programs'])
        complete &= valid
        frames.append(dict(run=key[0],frame=key[1],routingPassed=bool(valid),producer=p,expectedCameraInstances=instances.get(key)))
    return dict(complete=bool(complete),phase='native_water_sampling',matchedWaterExact=bool(control.get('exact')),
        frames=frames,wholePipelineReady=False,performanceMeasured=False,
        note='Requires exact independent water-material and blend controls; actual-native upstream HDR differences remain separately reported.')


def collect():
    configure();previous.collect();e=previous.expected(BASE)
    result=accept(read(BASE/'native-water-controls-report.json'),events(BASE),e,expected_instances(BASE,e))
    write(BASE/'native-water-sampling-report.json',result)
    print('V241 native water sampling:',result['complete'])


def deploy():
    configure();previous.deploy();print('V241 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
