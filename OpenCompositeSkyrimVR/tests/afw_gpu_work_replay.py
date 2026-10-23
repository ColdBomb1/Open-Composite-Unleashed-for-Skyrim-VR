"""V297: validate and time frozen complete GPU workloads before production integration."""
import argparse
import json
import math
import statistics
from pathlib import Path
import subprocess
import sys

import afw_gpu_depth_init as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v297-gpu-work-replay'
PRIOR=BASE.parent/'v296-gpu-depth-init'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v297-regression'
    suite.owned.capture.VERSION=297;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWGpuWorkReplay.h','AFWGpuWorkObserver.h','AFWGpuWorkReplayTests.cpp','AFWNativeExecutionCapture.h','AFWCompactSceneTrial.h',
        'AFWCompactManifestTests.cpp','AFWNativeResourceObserver.h','AFWDrawObserver.h','AFWDrawDetail.h',
        'AFWComputeReadObserver.h','AFWNativeMirror.h','Main.cpp','CMakeLists.txt'}


def prepare():
    job=_prepare();job['gpuWorkReplay']=True
    job['candidateDefinition']='V297 frozen GPU workload viability comparison; full native frame versus complete single-eye producer and warp; exact output reproduction required; retained shared work and CPU/allocation costs remain separate; native rendering retained'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    for device in ('hardware','warp'):
        suite.private.invoke([INPUT/'build/vs/Release/OCUAFWGpuWorkReplayTests.exe',device,BASE/f'gpu-work-{device}.json'],BASE/f'gpu-work-{device}.txt')
    with (BASE/'gpu-work-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_gpu_work_replay.py'],
            check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'gpuWorkReplay'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_gpu_work_replay.py'),
        INPUT/'src/AFWGpuWorkReplay.h',INPUT/'src/AFWGpuWorkObserver.h',INPUT/'tests/AFWGpuWorkReplayTests.cpp']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'gpu-work-collector-tests.txt']+[
        BASE/f'gpu-work-{device}.json' for device in ('hardware','warp')]
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        r=read(BASE/f'gpu-work-{device}.json');assert r['passed'] and r['debugWarnings']==0 and r['badPixelsRejected'] and r['budgetRejected'] and r['opaqueListsRejected']
        assert all(r[k]['complete'] for k in ('native','producer','blended','hooked'))
        assert read(suite.REGRESSION/f'manifest-{device}.json')['gpuWorkReplayPolicyTested']
    assert '\nOK\n' in (BASE/'gpu-work-collector-tests.txt').read_text();_verify()


def evidence(rows, extent=None):
    rows=list(rows);valid=len(rows)==2;details=[]
    for role in (False,True):
        matching=[r for r in rows if r.get('producer') is role]
        if len(matching)!=1:valid=False;continue
        r=matching[0];times=r.get('gpuMs',[]);outputs=r.get('outputs',[])
        good=r.get('complete') is True and not r.get('failure') and r.get('draws',0)>0
        good &= len(times)==9 and all(type(x) in (int,float) and math.isfinite(x) and x>0 for x in times)
        median=r.get('medianGpuMs')
        good &= type(median) in (int,float) and math.isfinite(median) and median>0
        if len(times)==9 and all(type(x) in (int,float) and math.isfinite(x) for x in times):
            good &= median==statistics.median(times)
        good &= r.get('snapshotTrafficTimed') is False and r.get('cpuCaptureTimed') is False
        good &= r.get('cpuUploadCostIncluded') is False
        good &= r.get('productionPerformanceMeasured') is False and r.get('retainedSharedNativeWorkIncluded') is (not role)
        good &= len(outputs)==(2 if role else 1) and all(x.get('available') is True and x.get('changedPixels')==0 for x in outputs)
        if extent:
            good &= extent[0]%2==0 and all((x.get('width'),x.get('height'))==(extent[0]//2 if role else extent[0],extent[1]) for x in outputs)
        valid &= good;details.append(dict(producer=role,valid=bool(good),frame=r.get('frame'),gpuMs=times,medianGpuMs=r.get('medianGpuMs')))
    result=dict(complete=bool(valid),measurements=details,productionPerformanceMeasured=False,
        interpretation='GPU workload viability estimate. Producer excludes retained shared native work, CPU uploads and allocation cost; state application included. Not end-to-end AFW FPS.')
    if valid:
        native,producer=details
        result.update(nativeGpuMs=native['medianGpuMs'],producerGpuMs=producer['medianGpuMs'],
            headroomBeforeRetainedWorkMs=native['medianGpuMs']-producer['medianGpuMs'])
    return result


def collect():
    configure();_collect()
    rows=[json.loads(line) for p in (BASE/'runtime').glob('*/gpu-work-replay.jsonl') for line in p.open()]
    # Older collectors copy their known files only. Bring in this bounded report.
    if not rows:
        from verify_afw_compact_boundaries import GAME
        import shutil
        for dest in (BASE/'runtime').iterdir():
            source=GAME/'NativePipelineCapture'/dest.name/'gpu-work-replay.jsonl'
            if source.exists():shutil.copyfile(source,dest/'gpu-work-replay.jsonl');rows += [json.loads(line) for line in source.open()]
    job=read(BASE/'scene-job.json')
    report=evidence(rows,(job['width'],job['height']));write(BASE/'gpu-viability.json',report)
    result=read(BASE/'selected-eye-report.json');result['gpuWorkReplay']=report
    result['complete'] &= report['complete'];write(BASE/'selected-eye-report.json',result)
    print('V297 GPU viability:',json.dumps(report))


def deploy():
    _deploy();print('V297 armed: complete GPU workload capture and verified replay timing; no production performance claim.')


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
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target','OCUAFWGpuWorkReplayTests',
            'OCUAFWZeroTextureTests','OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','OCUAFWCompactStereoInstanceTests','--parallel','4'],BASE/'water-build.txt')
        previous.previous.previous.previous.previous.water_proof.old.tests();previous.previous.previous.previous.previous.water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
