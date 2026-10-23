"""V245: batch native-coordinate volumetric generation, blur and composition."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_gaussian as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT,sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v245-native-volumetric-history'
PRIOR=BASE.parent/'v243-native-gaussian'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
PROGRAMS={
 'volumetric_apply':('b41509b62ae8ef25d57831119792d52718847c77d6c24d3c04911be3eed5d81d',{43,44},False),
 'volumetric_composite':('61b05505ceb5c0aa70c4eeaca233d5513774c55e8a13a2a2c4a3bf26af5cfc24',{1},False),
 'volumetric_blur_h':('8925048969d683bfffac58d2b6e2fd048b8c58847bae6fa66418759b57dd7128',{45},True),
 'volumetric_blur_v':('49d07b2de10aac48e585707a0a5e4558a14ccd4c0a297dc4974cd6a63be9950f',{43,44},True)}


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=245;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeVolumetricSampling'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWNativeVolumetricBlur.h','AFWNativeVolumetricTests.h',
        'AFWCompactReflectionTests.cpp','AFWCompactVolumetricTests.cpp','AFWCompactDepthStream.h','AFWCompactVolumetricBlur.h',
        'AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeVolumetricSampling']=True
    job['candidateDefinition']='V245 publishes declared initial volumetric history only after both owned eye copies, then audits the complete four-stage native-coordinate chain and next-frame history; V244 abort preserved as evidence'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('native-gaussian-report.json','native-water-sampling-report.json','scene-job.json')]
    assert read(files[0])['complete'] and read(files[0])['allFourExact'] and read(files[1])['complete']
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v243-reflection-proof.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    review=BASE.parent/'v244-native-volumetric/v244-failure-review.json'
    assert read(review)['complete'] is False
    write(BASE/'v244-history-failure-evidence.json',dict(path=str(review),sha256=sha(review)))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-volumetric-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_volumetric_history.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-volumetric-tests.json',dict(passed=True,testCases=13))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'reflections-{device}.json')['nativeVolumetricTested']
        assert read(BASE/f'manifest-{device}.json')['nativeVolumetricPolicyTested']
        volume=read(BASE/f'volumetric-{device}.json')
        assert volume['nativeVolumetricHistoryTested'] and len(volume['nativeCases'])==8 and len(volume['nativeHistoryCases'])==8
    assert read(BASE/'native-volumetric-tests.json')==dict(passed=True,testCases=13)
    assert read(BASE/'scene-job.json')['nativeVolumetricSampling'] is True
    evidence=read(BASE/'v244-history-failure-evidence.json')
    assert sha(Path(evidence['path']))==evidence['sha256']
    proof=BASE/'v243-reflection-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for relative in ('src/AFWNativeVolumetricBlur.h','tests/AFWNativeVolumetricTests.h','tests/AFWCompactVolumetricTests.cpp'):
        source=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'/relative
        snapshot=BASE/'source-snapshots'/source.name;shutil.copyfile(source,snapshot)
        result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_volumetric_history.py'),proof,BASE/'native-volumetric-tests.json',BASE/'v244-history-failure-evidence.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V245 verified: four-stage volumetric batch, exact native-coordinate bilateral filters, owned history, independent controls.')


def expected(folder):
    selected=previous.previous.expected(folder)
    result={k:{} for k in selected};lookup={v[0]:name for name,v in PROGRAMS.items()}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={};targets={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame');event=r.get('event')
            if event=='state':states[r['id']]=r
            elif event=='resource':resources[r['id']]=r
            elif event=='native_targets':targets[key]={s['resource']:(s['kind'],s['target']) for s in r['slots']}
            elif event=='command' and key in selected:
                s=states[r['state']];stage=s.get('cs') or s.get('ps') or {};code=stage.get('sha256');name=lookup.get(code)
                if not name:continue
                _,allowed,compute=PROGRAMS[name]
                if compute:
                    view=next(b['view'] for b in stage['bindings'] if b['slot']==0 and b['type']==4)
                else:view=s['outputs'][0]
                resource=view['resource'];kind,target=targets[key][resource]
                assert kind==0 and target in allowed
                d=resources[resource];bpp={54:2,26:4}.get(d['format']);assert bpp is not None
                e=result[key].setdefault(name,dict(draws=0,dispatches=0,programs={},width=d['width'],height=d['height'],bytesPerPixel=bpp,target=target))
                e['dispatches' if compute else 'draws']+=1;e['programs'][code]=e['programs'].get(code,0)+1
    return result


def accept(prior,rows,expected):
    found={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_volumetric_batch_end' and key in expected:
            duplicate|=key in found;found[key]=r
    coverage=prior.get('complete') is True and len(expected)==2 and set(found)==set(expected) and not duplicate
    frames=[]
    for key,expect in sorted(expected.items()):
        r=found.get(key,{});report=r.get('report',{});values=r.get('results',[]);stages={s.get('stage'):s for s in values}
        p=r.get('producer',{});pr=p.get('report',{});pv=p.get('stages',[]);produced={s.get('stage'):s for s in pv}
        good=(set(expect)==set(PROGRAMS) and len(values)==4 and set(stages)==set(PROGRAMS) and
            p.get('enabled') is True and len(pv)==4 and set(produced)==set(PROGRAMS))
        stage_results=[];readback=0
        for name,e in expect.items():
            s=stages.get(name,{});pixels=s.get('results',[]);compute=PROGRAMS[name][2]
            valid=(s.get('captured') is True and s.get('draws')==e['draws'] and s.get('referenceDraws')==2*e['draws'] and
                s.get('dispatches')==e['dispatches'] and s.get('referenceDispatches')==2*e['dispatches'] and s.get('programs')==e['programs'] and
                len(pixels)==2 and {(v.get('eye'),v.get('output')) for v in pixels}=={(0,0),(1,0)} and
                all(v.get('available') is True and v.get('comparison',{}).get('available') is True for v in pixels))
            if not compute:
                prod=produced.get(name,{})
                valid &= (prod.get('draws')==e['draws']>0 and prod.get('cameraDraws')==2*e['draws'] and prod.get('referenceDraws')==0 and
                    prod.get('dispatches')==0 and prod.get('exports')==1 and prod.get('programs')==e['programs'])
            else:
                prod=produced.get(name,{})
                valid &= (prod.get('draws')==0 and prod.get('cameraDraws')==0 and prod.get('dispatches')==e['dispatches']==1 and
                    prod.get('cameraDispatches')==2 and prod.get('referenceDraws')==0 and prod.get('referenceDispatches')==0 and prod.get('exports')==1 and prod.get('programs')==e['programs'])
            exact=valid and all(v['comparison'].get('changedBytes')==0 for v in pixels)
            good &= valid
            readback+=4*((e['width']+1)//2)*e['height']*e['bytesPerPixel']
            stage_results.append(dict(stage=name,coverage=bool(valid),exact=bool(exact),comparisons=pixels,expected=e))
        for owner,diagnostic in ((report,True),(pr,False)):
            good &= (owner.get('failure')=='' and owner.get('diagnostic') is diagnostic and
                owner.get('referenceUsedByProduction') is False and owner.get('nativeColorSeeds')==0 and (owner.get('depthCopies',-1)>=0 if diagnostic else owner.get('depthCopies')==0) and
                0<owner.get('allocatedBytes',0)<=owner.get('memoryBudget',0))
        good &= (pr.get('readbackBytes')==0 and report.get('readbackBytes')==readback<=report.get('readbackBudget',0))
        coverage &= good
        frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=stage_results,report=report,producer=p))
    raster_exact=coverage and all(s['exact'] for f in frames for s in f['stages'] if not PROGRAMS[s['stage']][2])
    all_exact=coverage and all(s['exact'] for f in frames for s in f['stages'])
    return dict(complete=bool(all_exact),coverage=bool(coverage),rasterExact=bool(raster_exact),allFourExact=bool(all_exact),frames=frames,
        wholePipelineReady=False,performanceMeasured=False,
        note='All four volumetric stages must match independent original shaders on the same owned inputs. History stays owned; diagnostic images cannot feed production. Actual-native comparisons remain separate.')



def failure_report(rows,error):
    failures=[]
    for run,r in rows:
        if r.get('event')!='command_failure':continue
        stream=r.get('depthStream',{})
        failures.append(dict(run=run,frame=r.get('frame'),reason=r.get('reason'),
            firstFailure=stream.get('firstFailure'),volumetric=stream.get('nativeVolumetricSampling')))
    if not failures:return None
    return dict(complete=False,coverage=False,allFourExact=False,rasterExact=False,
        failures=failures,collectorException=str(error),frames=[],
        wholePipelineReady=False,performanceMeasured=False,
        note='The captured stream aborted. No incomplete stage or stale report is accepted as success.')


def collect():
    configure()
    try:previous.collect()
    except (AssertionError,KeyError) as error:
        result=failure_report(events(BASE),error)
        if result is None:raise
        write(BASE/'native-volumetric-report.json',result)
        print('V245 rejected captured stream:',result['failures'])
        return
    result=accept(read(BASE/'native-gaussian-report.json'),events(BASE),expected(BASE))
    write(BASE/'native-volumetric-report.json',result)
    print('V245 all four volumetric stages exact:',result['complete'])


def deploy():
    configure();previous.deploy();print('V245 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
