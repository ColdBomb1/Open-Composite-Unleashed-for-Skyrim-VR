"""V298: include AFW's owned stream output in bounded GPU workload replay."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_gpu_work_replay as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v298-gpu-stream-replay'
# V297 passed rendering checks but its GPU probe rejected both measurements.
# Keep the last completely accepted rendering baseline rather than promoting
# an incomplete performance experiment to a successful result.
PRIOR=BASE.parent/'v296-gpu-depth-init'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy
_evidence=previous.evidence

def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v298-regression'
    suite.owned.capture.VERSION=298;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWGeometryStream.h','AFWGpuWorkObserver.h','AFWGpuWorkReplay.h','AFWGpuWorkReplayTests.cpp'}

def prepare():
    job=_prepare()
    job['candidateDefinition']='V298 frozen native/producer GPU workload comparison; owned explicit stream-output offsets included; adapter-budget-bounded resource storage; exact output reproduction; retained shared work remains separate; native renderer retained'
    write(BASE/'scene-job.json',job);return job

def test_ui():
    _test_ui()
    with (BASE/'gpu-stream-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_gpu_stream_replay.py'],check=True,stdout=log,stderr=subprocess.STDOUT)

def verify_bridge(**kwargs):
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_gpu_stream_replay.py'),INPUT/'src/AFWGeometryStream.h']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'gpu-stream-collector-tests.txt']
    return _bridge(**kwargs)

def verify():
    configure()
    for device in ('hardware','warp'):
        r=read(BASE/f'gpu-work-{device}.json')
        assert r['stream']['complete'] and r['stream']['streamDraws']==3 and r['unknownStreamRejected'] and r['automaticBudgetTested']
    assert '\nOK\n' in (BASE/'gpu-stream-collector-tests.txt').read_text();_verify()

def evidence(rows,extent=None):
    rows=list(rows);result=_evidence(rows,extent);valid=result['complete'];limits=[]
    for row in rows:
        limit=row.get('resourceLimit');size=row.get('resourceBytes');streams=row.get('streamDraws')
        good=type(limit) is int and 0<limit<=10*1024**3 and type(size) is int and 0<size<=limit
        good &= row.get('automaticResourceBudget') is True and row.get('streamReplayPolicy')=='owned_explicit_offsets'
        good &= type(streams) is int and streams>=(1 if row.get('producer') is True else 0)
        valid &= good
        limits.append({k:row.get(k) for k in ('producer','resourceLimit','resourceBytes','adapterBudget','adapterUsageAtStart','streamDraws')})
    result['complete']=bool(valid);result['resourceStorage']=limits
    if not valid:
        for k in ('nativeGpuMs','producerGpuMs','headroomBeforeRetainedWorkMs'):result.pop(k,None)
    return result

def collect():
    configure();_collect()

def deploy():
    _deploy();print('V298 armed: native/producer GPU workload comparison with owned stream-output replay and bounded available GPU memory.')

chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
previous.evidence=evidence
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=parser.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target','OCUAFWGpuWorkReplayTests',
            'OCUAFWGeometryStreamTests','OCUAFWZeroTextureTests','OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','OCUAFWCompactStereoInstanceTests','--parallel','4'],BASE/'water-build.txt')
        owner=previous
        while not hasattr(owner,'water_proof'):owner=owner.previous
        owner.water_proof.old.tests();owner.water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
