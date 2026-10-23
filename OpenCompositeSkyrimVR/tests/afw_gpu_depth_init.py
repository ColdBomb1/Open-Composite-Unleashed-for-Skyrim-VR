"""V296: GPU depth initialization and removal of provably redundant initialization."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import sys

import afw_gpu_zero_atlases as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v296-gpu-depth-init'
PRIOR=BASE.parent/'v295-gpu-zero-atlases'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy
_prior_zero=previous.zero_evidence
POLICY='private_color_and_depth_gpu_zero_with_cpu_fallback'


def compatible_zero_evidence(rows):
    # Retain V295's count/byte checks while validating the expanded policy
    # below. This translates the old report schema, not captured pixels.
    translated=[copy.deepcopy(row) for row in rows if row.get('event')=='frame_end' and row.get('colorFrame')]
    for row in translated:
        zero=row.get('zeroInitialization',{})
        for part in [zero.get(k,{}) for k in ('materials','waterMasks','ui','forward')]+list(zero.get('screen',{}).values()):
            if part.get('policy')==POLICY:part['policy']='private_color_gpu_zero_depth_and_unsupported_cpu'
    return _prior_zero(translated)


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    previous.zero_evidence=compatible_zero_evidence
    suite.REGRESSION=BASE.parent/'v296-regression'
    suite.owned.capture.VERSION=296;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWZeroTexture.h','AFWZeroTextureTests.cpp','AFWNativeScreenPass.h'}


def prepare():
    job=_prepare()
    job['candidateDefinition']='V296 GPU-zero private depth, exact unbound depth bridges, and no redundant initialization before immediate full writes; bounded transient memory and predication fallback; native rendering retained'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    with (BASE/'gpu-depth-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_gpu_depth_init.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_gpu_depth_init.py')]
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'gpu-depth-collector-tests.txt']
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        r=read(BASE/f'gpu-zero-{device}.json')
        assert r['depthAndOverwriteCases']==4
        assert all(r[k] for k in ('depthStencilPartialCopies','redundantInitializationAvoided','scratchBudgetPreserved'))
        z=r['initialization'];assert z['depthGpuImages']>0 and z['depthBridgeImages']>0 and z['fullyOverwrittenImages']>0
        assert z['policy']==POLICY
    assert '\nOK\n' in (BASE/'gpu-depth-collector-tests.txt').read_text()
    _verify()


def depth_evidence(rows):
    rows=list(rows)
    baseline=compatible_zero_evidence(rows)
    frames=[r for r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    valid=baseline['complete'];reports=[]
    for row in frames:
        zero=row.get('zeroInitialization',{})
        material=[zero.get(k,{}) for k in ('materials','waterMasks','ui','forward')]
        screen=list(zero.get('screen',{}).values())
        good=True
        for part in material+screen:
            counts=[part.get(k) for k in ('depthGpuImages','depthBridgeImages','depthBridgeBytes','fullyOverwrittenImages','fullyOverwrittenBytes','peakScratchBytes')]
            good &= all(type(v) is int and v>=0 for v in counts) and part.get('policy')==POLICY
            if all(type(v) is int for v in counts):
                good &= counts[1]<=counts[0]<=part.get('gpuImages',-1)
                good &= (counts[1]==0)==(counts[2]==0) and (counts[3]==0)==(counts[4]==0)
                good &= (counts[1]==0)==(counts[5]==0) and counts[5]<=1536*1024*1024
                good &= counts[2]>=counts[5]
        if good:
            good &= sum(p['depthGpuImages'] for p in screen)>0
            good &= sum(p['fullyOverwrittenImages'] for p in screen)>0
            # This run has no active predicates or unsupported depth formats.
            # Any CPU fallback here means the intended reduction did not occur.
            good &= sum(p['cpuBytes'] for p in material+screen)==0
        valid &= good
        reports.append(dict(frame=row.get('frame'),valid=bool(good),reports=zero))
    return dict(complete=bool(valid),frames=reports,performanceMeasured=False)


def collect():
    configure();_collect()
    rows=[json.loads(line) for name in ('compact-scene.jsonl','producer-continuation.jsonl')
        for path in (BASE/'runtime').glob('*/'+name) for line in path.open()]
    r=read(BASE/'selected-eye-report.json');r['gpuDepthInitialization']=depth_evidence(rows)
    r['complete'] &= r['gpuDepthInitialization']['complete'];write(BASE/'selected-eye-report.json',r)
    print('V296 depth initialization and full overwrite:',r['complete'])


def deploy():
    _deploy();print('V296 armed: GPU depth initialization and direct full writes; original depth bindings and native rendering retained.')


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
            'OCUAFWZeroTextureTests','OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','OCUAFWCompactStereoInstanceTests','--parallel','4'],BASE/'water-build.txt')
        previous.previous.previous.previous.water_proof.old.tests();previous.previous.previous.previous.water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
