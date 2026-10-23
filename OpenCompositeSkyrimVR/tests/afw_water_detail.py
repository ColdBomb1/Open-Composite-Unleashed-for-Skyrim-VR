"""V287: guarded current-frame shallow-water fine-detail quality experiment."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_water_refraction_evidence as previous
import afw_water_detail_proof as proof
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v287-water-detail'
PRIOR=BASE.parent/'v286-water-refraction-evidence'
suite=previous.suite
read,write=previous.read,previous.write
_configure=previous.configure
_prepare=previous.prepare
_test_ui=previous.test_ui
_verify=previous.verify
_bridge=previous.verify_bridge
_collect=previous.collect
_deploy=previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v287-regression'
    suite.owned.capture.VERSION=287;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWCompactWaterInputs.h','AFWFinishedWaterSource.h','AFWFinishedEyeWater.h',
        'AFWFinishedWaterTests.cpp','AFWCompactWaterInputTests.cpp','water-detail.hlsl','AFWFinishedFrameWarp.h','CMakeLists.txt'}


def prepare():
    job=_prepare();job['finishedWaterDetailProgram']=dict(read(BASE/'water-shaders/program.json'),entry='main')
    job['candidateDefinition']='V287 bounded quality experiment: thin-water fine detail follows opaque depth; surface geometry/reflection and history unchanged; current private producer inputs only; native renderer retained; no performance claim'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    with (BASE/'water-detail-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_water_detail.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'finishedWaterDetailProgram'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('afw_water_detail_proof.py'),Path(__file__).with_name('test_afw_water_detail.py'),
        INPUT/'src/AFWFinishedWaterSource.h',INPUT/'src/AFWCompactWaterInputs.h',INPUT/'tests/AFWFinishedWaterTests.cpp',INPUT/'tests/AFWCompactWaterInputTests.cpp',
        ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeWater.h',proof.SHADER]
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'water-detail-proof.json',BASE/'water-detail-collector-tests.txt',BASE/'water-shaders/water-detail.dxbc']
    return _bridge(**kwargs)


def verify():
    configure();r=read(BASE/'water-detail-proof.json')
    assert r['passed'] and r['binary']['sha256']==sha(proof.BINARY) and r['shader']['sha256']==sha(proof.SHADER)
    assert read(BASE/'scene-job.json')['finishedWaterDetailProgram']==dict(r['program'],entry='main')
    assert sha(Path(r['program']['path']))==r['program']['sha256']
    for report in r['reports']:assert sha(Path(report['path']))==report['sha256']
    for device in ('hardware','warp'):
        assert read(BASE/f'water-{device}/result.json')['borrowedSourceGuardTested']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['waterDetailPolicyTested']
    assert '\nOK\n' in (BASE/'water-detail-collector-tests.txt').read_text()
    _verify()


def water_detail_evidence(rows):
    rows=list(rows);headers=[r for _,r in rows if r.get('event')=='header']
    warps=[r for _,r in rows if r.get('event')=='finished_frame_warp']
    valid=bool(headers) and all(r.get('finishedWaterDetail') is True for r in headers) and len(warps)==4
    frames=[]
    for r in warps:
        w=r.get('waterDetail',{});s=w.get('source',{})
        ok=w.get('enabled') is True and w.get('applied') is True and w.get('depthChanged') is False and w.get('nativeDraws')==0
        ok &= w.get('gamePostProcessing') is False and w.get('qualityCertified') is False
        ok &= s.get('ready') is True and s.get('borrowedPlanes')==2 and s.get('copies')==0 and s.get('nativeInputs')==s.get('diagnosticInputs')==0
        ok &= (s.get('frame'),s.get('generation'),s.get('eye'))==(r.get('frame'),r.get('generation'),r.get('sourceEye'))
        valid &= ok;frames.append(dict(frame=r.get('frame'),eye=r.get('sourceEye'),complete=bool(ok)))
    return dict(complete=bool(valid),frames=frames,qualityCertified=False,performanceMeasured=False)


def collect():
    configure();_collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    r=read(BASE/'selected-eye-report.json');r['waterDetail']=water_detail_evidence(rows);r['complete'] &= r['waterDetail']['complete']
    write(BASE/'selected-eye-report.json',r);print('V287 current-only thin-water detail:',r['complete'])


def deploy():
    _deploy();print('V287 armed: thin-water fine-detail visual experiment. Native rendering remains active; no continuous performance measurement.')


previous.configure=configure;previous.prior.configure=configure;previous.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=parser.parse_args().action
    configure()
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target','OCUAFWFinishedWaterTests','--parallel','4'],BASE/'water-build.txt')
        proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
