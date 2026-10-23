"""V242: native-coordinate reflection raster plus independent blur controls."""
import argparse
import json
from pathlib import Path
import subprocess
import shutil
import sys

import afw_native_water_sampling_checked as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v242-native-reflection-batch'
PRIOR=BASE.parent/'v241-native-water-sampling'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
PROGRAMS={
 'normal_downsample':('51e4483d6724f6c01829e62e4b751443460f7941a480df55df027ebd6c52d933',6,False),
 'ssr_raytrace':('a83fb7eb2c79c46934786a38bca56986837c07a5677bd3ec5fff1e21ebd5d6c9',110,False),
 'ssr_blur_h':('514b24ca90c4e4cd804981e4fb027e05c0227e4b3c3fe52e34d3a99d86494bd2',111,True),
 'ssr_blur_v':('7f319d9761ae91b57a8a039b619d94a95458e8cb9d914928708dc2b54d3d7edc',109,True)}


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=242;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeReflectionBatch'}
    engine.CHANGED={'AFWNativeWaterControl.h','AFWNativeScreenPass.h','AFWNativeReflectionTests.h',
        'AFWCompactDepthStream.h','AFWCompactReflections.h','AFWCompactSceneTrial.h',
        'AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeReflectionBatch']=True
    job['candidateDefinition']='V242 batch: normal downsample and SSR raytrace retain original pixel shaders, constants, samplers and coordinates on owned inputs; independently audit both raster outputs and both original Gaussian blur stages including odd-width overlap'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('native-water-sampling-report.json','native-water-controls-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:2])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v241-water-proof.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'reflection-batch-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_reflection_batch.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'reflection-batch-tests.json',dict(passed=True,testCases=9))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['nativeReflectionBatchTested']
        assert read(BASE/f'manifest-{device}.json')['nativeReflectionPolicyTested']
    assert read(BASE/'reflection-batch-tests.json')==dict(passed=True,testCases=9)
    assert read(BASE/'scene-job.json')['nativeReflectionBatch'] is True
    proof=BASE/'v241-water-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for relative in ('src/AFWNativeScreenPass.h','tests/AFWNativeReflectionTests.h'):
        source=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'/relative
        snapshot=BASE/'source-snapshots'/source.name
        shutil.copyfile(source,snapshot)
        result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    result['collectorRevision']=dict(originalRunner=str(Path(__file__).with_name('afw_native_water_sampling.py')),
        correctedRunner=str(Path(__file__).with_name('afw_native_water_sampling_checked.py')),
        change='V241 producer routing is validated directly; retired water-raster draw counters are not required or rewritten.')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_reflection_batch.py'),proof,BASE/'reflection-batch-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V242 verified: original-coordinate raster producer, isolated four-stage controls, odd-width output and no reference export.')


def expected(folder):
    selected=previous.previous.expected(folder)
    result={k:{} for k in selected}
    lookup={v[0]:name for name,v in PROGRAMS.items()}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={};targets={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame');event=r.get('event')
            if event=='state':states[r['id']]=r
            elif event=='resource':resources[r['id']]=r
            elif event=='native_targets':targets[key]={(s['kind'],s['target']):s['resource'] for s in r['slots']}
            elif event=='command' and key in selected:
                s=states[r['state']];code=(s.get('cs') or s.get('ps') or {}).get('sha256');name=lookup.get(code)
                if not name:continue
                _,target,compute=PROGRAMS[name];d=resources[targets[key][0,target]]
                bpp={28:4,10:8,26:4}.get(d['format'])
                assert bpp is not None,('unqualified reflection format',d)
                item=result[key].setdefault(name,dict(draws=0,dispatches=0,programs={},width=d['width'],height=d['height'],bytesPerPixel=bpp))
                item['dispatches' if compute else 'draws']+=1
                item['programs'][code]=item['programs'].get(code,0)+1
    return result


def accept(prior,rows,expected):
    found={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_reflection_batch_end' and key in expected:
            duplicate|=key in found;found[key]=r
    coverage=prior.get('complete') is True and len(expected)==2 and set(found)==set(expected) and not duplicate
    frames=[]
    for key,expect in sorted(expected.items()):
        r=found.get(key,{});report=r.get('report',{});values=r.get('results',[]);stages={s.get('stage'):s for s in values}
        p=r.get('producer',{});pr=p.get('report',{});pv=p.get('stages',[]);produced={s.get('stage'):s for s in pv}
        good=(set(expect)==set(PROGRAMS) and len(values)==4 and set(stages)==set(PROGRAMS) and
            p.get('enabled') is True and len(pv)==2 and set(produced)=={'normal_downsample','ssr_raytrace'})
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
            exact=valid and all(v['comparison'].get('changedBytes')==0 for v in pixels)
            good &= valid
            readback+=4*((e['width']+1)//2)*e['height']*e['bytesPerPixel']
            stage_results.append(dict(stage=name,coverage=bool(valid),exact=bool(exact),comparisons=pixels,expected=e))
        for owner,diagnostic in ((report,True),(pr,False)):
            good &= (owner.get('failure')=='' and owner.get('diagnostic') is diagnostic and
                owner.get('referenceUsedByProduction') is False and owner.get('nativeColorSeeds')==0 and owner.get('depthCopies')==0 and
                0<owner.get('allocatedBytes',0)<=owner.get('memoryBudget',0))
        good &= (pr.get('readbackBytes')==0 and report.get('readbackBytes')==readback<=report.get('readbackBudget',0))
        coverage &= good
        frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=stage_results,report=report,producer=p))
    raster_exact=coverage and all(s['exact'] for f in frames for s in f['stages'] if not PROGRAMS[s['stage']][2])
    all_exact=coverage and all(s['exact'] for f in frames for s in f['stages'])
    return dict(complete=bool(raster_exact),coverage=bool(coverage),rasterExact=bool(raster_exact),allFourExact=bool(all_exact),frames=frames,
        wholePipelineReady=False,performanceMeasured=False,
        note='Raster correctness requires byte-exact independent original-shader controls. Blur mismatches remain explicit diagnostic findings; actual-native upstream differences are retained.')


def collect():
    configure();previous.collect()
    result=accept(read(BASE/'native-water-sampling-report.json'),events(BASE),expected(BASE))
    write(BASE/'native-reflection-batch-report.json',result)
    print('V242 reflection coverage:',result['coverage'],'raster exact:',result['rasterExact'],'all four exact:',result['allFourExact'])


def deploy():
    configure();previous.deploy();print('V242 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
