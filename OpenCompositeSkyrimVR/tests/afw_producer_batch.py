"""V299: cached producer descriptions, GPU-only audits, and direct post-input reuse."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_gpu_depth_init as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v299-producer'
PRIOR = BASE.parent / 'v296-gpu-depth-init'
suite = previous.suite
read, write = previous.read, previous.write
_configure, _prepare, _test_ui = previous.configure, previous.prepare, previous.test_ui
_verify, _bridge, _collect, _deploy = previous.verify, previous.verify_bridge, previous.collect, previous.deploy
CHANGED = {'AFWProducerState.h', 'AFWProducerStateTests.cpp', 'AFWScreenAtlasCache.h', 'AFWScreenAtlasTests.cpp',
           'AFWNativeExecutionCapture.h', 'AFWNativeScreenAudit.h', 'AFWNativeScreenPass.h', 'AFWCompactDepthStream.h',
           'AFWCompactSceneTrial.h', 'AFWFinishedFrameTests.cpp', 'AFWGpuCost.h', 'AFWFinishedCost.cpp', 'AFWFinishedWaterTests.cpp', 'CMakeLists.txt'}
# V297/V298 recorder support remains compiled but disabled in this job. The
# accepted rendering baseline predates those already-tested support changes.
CHANGED |= {'AFWGpuWorkReplay.h', 'AFWGpuWorkObserver.h', 'AFWGpuWorkReplayTests.cpp', 'AFWGeometryStream.h',
            'AFWCompactManifestTests.cpp', 'AFWNativeResourceObserver.h', 'AFWDrawObserver.h', 'AFWDrawDetail.h',
            'AFWComputeReadObserver.h', 'AFWNativeMirror.h', 'Main.cpp'}


def configure():
    previous.BASE = BASE; previous.PRIOR = PRIOR; _configure()
    suite.REGRESSION = BASE.parent / 'v299-regression'
    suite.owned.capture.VERSION = 299; suite.owned.capture.verify = verify
    suite.CHANGED |= CHANGED


def prepare():
    job = _prepare()
    job.pop('gpuWorkReplay', None)
    job['reuseScreenAtlases'] = True
    job['candidateDefinition'] = ('V299 cached immutable shader/layout descriptions with live bindings; no disabled-audit CPU reads; '
        'revision-checked producer atlas reuse; full-frame GPU recording removed; native rendering retained pending replacement')
    write(BASE / 'scene-job.json', job)
    return job


def focused():
    suite.private.invoke(['cmake', '--build', INPUT / 'build/vs', '--config', 'Release', '--target',
        'OCUAFWProducerStateTests', 'OCUAFWScreenAtlasTests', 'OCUAFWFinishedFrameTests', 'OCUAFWFinishedCost',
        'OCUAFWFinishedWaterTests', 'OpenCompositeInput', '--parallel', '4'], BASE / 'batch-build.txt')
    for device in ('hardware', 'warp'):
        for target, name in [('OCUAFWProducerStateTests', 'producer-state'), ('OCUAFWScreenAtlasTests', 'atlas'), ('OCUAFWFinishedFrameTests', 'audit-frame')]:
            suite.private.invoke([INPUT / f'build/vs/Release/{target}.exe', device, BASE / f'{name}-{device}.json'], BASE / f'{name}-{device}.txt')


def test_ui():
    _test_ui()
    focused()
    with (BASE / 'batch-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', str(Path(__file__).parent),
            '-p', 'test_afw_producer_batch.py'], check=True, stdout=log, stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed'] = set(kwargs.get('extra_allowed', ())) | {'reuseScreenAtlases'}
    kwargs['extra_sources'] = list(kwargs.get('extra_sources', ())) + [Path(__file__), Path(__file__).with_name('test_afw_producer_batch.py'), Path(__file__).with_name('afw_component_cost.py')]
    kwargs['extra_sources'] += [p for directory in ('src', 'tests') for p in (INPUT / directory).iterdir() if p.name in CHANGED]
    kwargs['extra_assets'] = list(kwargs.get('extra_assets', ())) + [BASE / 'batch-collector-tests.txt']
    kwargs['extra_assets'] += [BASE / f'{name}-{device}.json' for device in ('hardware', 'warp') for name in ('producer-state', 'atlas', 'audit-frame')]
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware', 'warp'):
        for name in ('producer-state', 'atlas', 'audit-frame'):
            result = read(BASE / f'{name}-{device}.json')
            assert result['passed'] and result['debugWarnings'] == 0
    assert read(BASE / 'scene-job.json')['reuseScreenAtlases'] is True
    assert not read(BASE / 'scene-job.json').get('gpuWorkReplay', False)
    _verify()


def evidence(execution, rows):
    ends = [r for r in execution if r.get('event') == 'producer_frame_end']
    frames = [r for r in rows if r.get('event') == 'frame_end' and r.get('colorFrame')]
    # Reports are nested by feature; count producer cache use, never reference use.
    reuse = []
    def visit(value):
        if isinstance(value, dict):
            if value.get('diagnostic') is False and 'atlasInputReuses' in value:
                reuse.append({k: value[k] for k in ('atlasInputReuses', 'avoidedInputPackBytes')})
            for item in value.values(): visit(item)
        elif isinstance(value, list):
            for item in value: visit(item)
    for row in rows: visit(row)
    valid = bool(ends and frames and reuse)
    valid &= all(all(type(e.get(k)) is int and e[k] >= 0 for k in
                 ('producerStateEntries', 'producerStateBuilds', 'producerStateHits', 'producerStateEvictions'))
                 and e['producerStateEntries'] <= 512 and e['producerStateHits'] > 0 for e in ends)
    valid &= any(type(r['atlasInputReuses']) is int and type(r['avoidedInputPackBytes']) is int and
                 r['atlasInputReuses'] > 0 and r['avoidedInputPackBytes'] > 0 for r in reuse)
    return dict(complete=bool(valid),descriptions=ends,inputReuse=reuse,nativeRenderingSuppressed=False,
                performanceMeasured=False,wholePipelineReady=False)


def collect():
    configure(); _collect()
    execution=[]; rows=[]
    for folder in (BASE / 'runtime').iterdir():
        if not folder.is_dir(): continue
        for name, target in [('execution.jsonl', execution), ('compact-scene.jsonl', rows), ('producer-continuation.jsonl', rows)]:
            path=folder/name
            if path.exists(): target.extend(json.loads(line) for line in path.open())
    result=evidence(execution, rows);write(BASE / 'producer-batch-result.json', result)
    report=read(BASE / 'selected-eye-report.json');report['producerBatch']=result;report['complete'] &= result['complete'];write(BASE / 'selected-eye-report.json', report)
    print('V299 producer batch:', result['complete'])


def deploy():
    _deploy(); print('V299 armed: one combined producer-cache and atlas-reuse check; native rendering retained, no full-frame GPU recording.')


chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','focused','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action == 'tests':
        focused()
        owner=previous
        while not hasattr(owner,'water_proof'):owner=owner.previous
        owner.water_proof.old.tests();owner.water_proof.tests();suite.tests()
    elif action in ('focused','verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
