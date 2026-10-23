"""V243: exact native-coordinate Gaussian filtering in one-eye dispatch regions."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_reflection_batch as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v243-native-gaussian'
PRIOR=BASE.parent/'v242-native-reflection-batch'
read,write=previous.read,previous.write
PROGRAMS=previous.PROGRAMS
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure();previous.accept=accept
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=243;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeGaussianSampling'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWNativeGaussian.h','AFWNativeGaussianTests.h','AFWCompactReflectionTests.cpp',
        'AFWCompactDepthStream.h','AFWCompactReflections.h','AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeGaussianSampling']=True
    job['candidateDefinition']='V243 batched H/V Gaussian producers preserve native UVs and exact filter order, dispatch only the chosen eye plus halo, and compare every stage against isolated original shaders'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('native-reflection-batch-report.json','native-water-sampling-report.json','scene-job.json')]
    report=read(files[0]);assert report['complete'] and report['rasterExact'] and not report['allFourExact'] and read(files[1])['complete']
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v242-reflection-proof.json',dict(rasterExact=True,blurExact=False,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-gaussian-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_gaussian.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-gaussian-tests.json',dict(passed=True,testCases=10))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'reflections-{device}.json')['nativeGaussianTested']
        assert read(BASE/f'manifest-{device}.json')['nativeGaussianPolicyTested']
    assert read(BASE/'native-gaussian-tests.json')==dict(passed=True,testCases=10)
    assert read(BASE/'scene-job.json')['nativeGaussianSampling'] is True
    proof=BASE/'v242-reflection-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for relative in ('src/AFWNativeGaussian.h','tests/AFWNativeGaussianTests.h'):
        source=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'/relative
        snapshot=BASE/'source-snapshots'/source.name;shutil.copyfile(source,snapshot)
        result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_gaussian.py'),proof,BASE/'native-gaussian-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V243 verified: exact original Gaussian math, native-coordinate sampling, eye-region dispatch and independent references.')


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
                owner.get('referenceUsedByProduction') is False and owner.get('nativeColorSeeds')==0 and owner.get('depthCopies')==0 and
                0<owner.get('allocatedBytes',0)<=owner.get('memoryBudget',0))
        good &= (pr.get('readbackBytes')==0 and report.get('readbackBytes')==readback<=report.get('readbackBudget',0))
        coverage &= good
        frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=stage_results,report=report,producer=p))
    raster_exact=coverage and all(s['exact'] for f in frames for s in f['stages'] if not PROGRAMS[s['stage']][2])
    all_exact=coverage and all(s['exact'] for f in frames for s in f['stages'])
    return dict(complete=bool(all_exact),coverage=bool(coverage),rasterExact=bool(raster_exact),allFourExact=bool(all_exact),frames=frames,
        wholePipelineReady=False,performanceMeasured=False,
        note='All four stages must match their independent original-shader controls byte-for-byte. Region-limited blur dispatch retains native sampling coordinates; actual-native upstream differences remain separate.')



def collect():
    configure();previous.collect()
    result=read(BASE/'native-reflection-batch-report.json')
    write(BASE/'native-gaussian-report.json',result)
    print('V243 all four reflection stages exact:',result['complete'])


def deploy():
    configure();previous.deploy();print('V243 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
