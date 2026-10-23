"""V295: initialize private color atlases on the GPU without CPU zero uploads."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import sys

import afw_reflection_cache as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v295-gpu-zero-atlases'
PRIOR=BASE.parent/'v294-reflection-cache'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v295-regression'
    suite.owned.capture.VERSION=295;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWZeroTexture.h','AFWZeroTextureTests.cpp','AFWNativeScreenPass.h',
        'AFWNativeCoordinateMaterials.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h','CMakeLists.txt'}


def prepare():
    job=_prepare()
    job['candidateDefinition']='V295 GPU-zero private color atlases; identical inactive-eye zero values, original depth/copy bridge initialization and predication fallback; four diagnostic and eight continuation frames; native rendering retained'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    for device in ('hardware','warp'):
        suite.private.invoke([INPUT/'build/vs/Release/OCUAFWZeroTextureTests.exe',device,BASE/f'gpu-zero-{device}.json'],BASE/f'gpu-zero-{device}.txt')
    with (BASE/'gpu-zero-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_gpu_zero_atlases.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_gpu_zero_atlases.py'),
        INPUT/'src/AFWZeroTexture.h',INPUT/'tests/AFWZeroTextureTests.cpp',INPUT/'CMakeLists.txt']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'gpu-zero-collector-tests.txt']+[
        BASE/f'gpu-zero-{device}.json' for device in ('hardware','warp')]
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        report=read(BASE/f'gpu-zero-{device}.json')
        assert report['passed'] and report['formatCases']==51 and report['debugWarnings']==0
        assert all(report[k] for k in ('exactPixels','bothEyesAndOddExtents','depthBindingsPreserved','predicationPreserved','pipelineStatePreserved'))
        assert report['initialization']['gpuImages']>0 and report['initialization']['cpuImages']>0
        assert report['performanceMeasured'] is False
    assert '\nOK\n' in (BASE/'gpu-zero-collector-tests.txt').read_text()
    _verify()


def zero_evidence(rows):
    frames=[r for r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    valid=len(frames)==12 and len({r.get('frame') for r in frames})==12
    result=[]
    for row in frames:
        zero=row.get('zeroInitialization',{})
        material=[zero.get(k,{}) for k in ('materials','waterMasks','ui','forward')]
        screen=[zero.get('screen',{}).get(k,{}) for k in ('reflection','terminal','hdr','volumetric','water')]
        parts=material+screen
        good=True
        for part in parts:
            counts=[part.get(k) for k in ('gpuImages','gpuBytes','cpuImages','cpuBytes')]
            good &= all(type(v) is int and v>=0 for v in counts)
            good &= part.get('policy')=='private_color_gpu_zero_depth_and_unsupported_cpu'
            if all(type(v) is int for v in counts):
                good &= (counts[0]==0)==(counts[1]==0) and (counts[2]==0)==(counts[3]==0)
        if good:
            good &= sum(p['gpuImages'] for p in material)>0 and sum(p['gpuImages'] for p in screen)>0
        valid &= good
        result.append(dict(frame=row.get('frame'),valid=bool(good),reports=zero))
    return dict(complete=bool(valid),frames=result,performanceMeasured=False)


def collect():
    configure();_collect()
    def rows(base):
        return [json.loads(line) for name in ('compact-scene.jsonl','producer-continuation.jsonl')
            for path in (base/'runtime').glob('*/'+name) for line in path.open()]
    current=rows(BASE)
    result=read(BASE/'selected-eye-report.json');result['gpuZeroAtlases']=zero_evidence(current)
    result['complete'] &= result['gpuZeroAtlases']['complete'];write(BASE/'selected-eye-report.json',result)
    comparison={}
    for label,base in [('prior',PRIOR),('current',BASE)]:
        frames=[r for r in (current if base==BASE else rows(base)) if r.get('event')=='frame_end' and r.get('producerContinuation')]
        comparison[label]=dict(frames=len(frames),commandPhasesCpuMs={k:statistics.mean(r['commandPhasesCpuMs'][k] for r in frames)
            for k in frames[0]['commandPhasesCpuMs']} if frames else {})
    comparison.update(performanceMeasured=False,units='diagnostic CPU wall milliseconds; different live runs, not a controlled GPU benchmark')
    write(BASE/'cpu-comparison.json',comparison)
    print('V295 GPU-zero private atlases:',result['complete'])


def deploy():
    _deploy();print('V295 armed: GPU-zero private color atlases, preserved depth and predication fallbacks; native rendering retained.')


chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=parser.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',
            'OCUAFWZeroTextureTests','OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','OCUAFWCompactStereoInstanceTests','--parallel','4'],BASE/'water-build.txt')
        previous.previous.previous.water_proof.old.tests();previous.previous.previous.water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
