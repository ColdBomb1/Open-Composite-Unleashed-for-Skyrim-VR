"""Validate V141 startup activation and preserve immutable V140 camera proofs."""
from datetime import datetime
import json
from pathlib import Path
import shutil
from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha
from verify_afw_native_execution_domains import RESOURCE_APIS
from verify_afw_world_camera_domains import evidence as camera_evidence

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v141-capture-activation'
PREVIOUS = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v140-world-camera-domains/verification.json'


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def evidence():
    previous = read(PREVIOUS)
    assert previous['passed'] and not previous['wholePipelineReady'] and not previous['performanceMeasured']
    changed = {'AFWNativeExecutionCapture.h', 'Main.cpp', 'AFWNativeExecutionTests.cpp',
               'AFWNativeResourceTests.cpp', 'afw_native_execution.py'}
    for item in previous['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in changed:
            assert sha(Path(item['path'])) == item['sha256']
    assert camera_evidence() == previous['proofs']
    for item in previous['binaries']:
        if Path(item['path']).name not in {'OpenCompositeInput.dll', 'OCUAFWNativeExecutionTests.exe', 'OCUAFWNativeResourceTests.exe'}:
            assert sha(Path(item['path'])) == item['sha256']
    for item in previous['data']:
        assert sha(Path(item['path'])) == item['sha256']
    failed = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v140-native-execution/runtime/133936-1701576656/execution.jsonl'
    rows = [json.loads(line) for line in failed.read_text(encoding='utf-8').splitlines()]
    assert len(rows) == 3 and rows[-1]['failed'] and rows[-1]['commands'] == 0
    assert rows[-1]['reason'] == 'observer_coverage_failure'
    assert rows[1]['compute'] is False and rows[1]['computeReason'] == 'none'
    assert rows[1]['namedBoundaries'] == 0 and rows[1]['captureThread'] == 0
    deployment = read(failed.parents[2]/'deployment.json')
    assert deployment['status'] == 'restored'
    proofs = []
    for device in ('hardware', 'warp'):
        execution, resource = (read(BASE/f'{name}-{device}.json') for name in ('execution', 'resource'))
        for result in (execution, resource):
            assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
            assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assert execution['observerActivationRaceCovered'] and execution['startupConstantUploadsRetained']
        assert execution['earlyDrawPixelsUnchanged'] == 221 and execution['failedInstallRejected'] == 3
        assert execution['pixelsUnchanged'] == 663 and execution['commands'] == 4
        assert execution['handoffPixelsUnchanged'] == 3536
        assert execution['handoffWorldFrames'] == 6 and execution['handoffMenuFrames'] == 4
        assert resource['pixelsUnchanged'] == 1989
        for name in ('instancedGeometryUploadsExact', 'inputAssemblerBindingsExact', 'missedLayoutCreationExplicit',
                     'namedGlobalUploadsOnLargeDraws', 'sameSlotUnrelatedLayoutExcluded', 'perDrawUploadsRemainExcluded'):
            assert resource[name]
        assert all(resource['resourceOperations'][op] > 0 for op in RESOURCE_APIS)
        captures = []
        for result in (execution, resource):
            capture = Path(result['capture'])/'execution.jsonl'
            records = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
            starts = [r for r in records if r['event'] == 'hook_health' and r['startingObservation']]
            assert len(starts) == 1 and starts[0]['contextAttached'] and starts[0]['install']
            assert starts[0]['compute'] and starts[0]['draws'] and starts[0]['commandAttempts'] == 0
            assert starts[0]['phaseFrames'] == [0]*5 and records[-1]['failed'] is False
            if result is resource:
                assert records[-1]['geometrySnapshots'] == 3 and not records[-1]['geometryMissing']
                assert records[-1]['layoutSnapshots'] == 2 and records[-1]['layoutMissing'] == 1
            for path in (capture.parent/'cpu-constants').glob('*.bin'):
                assert sha(path) == path.stem
            captures.append(dict(path=str(capture), sha256=sha(capture)))
        proofs.append(dict(device=device, captures=captures,
            files=[dict(path=str(BASE/f'{name}-{device}.json'), sha256=sha(BASE/f'{name}-{device}.json'))
                   for name in ('execution', 'resource')]))
    return dict(devices=proofs, historicalWorldCameraProof=dict(path=str(PREVIOUS), sha256=sha(PREVIOUS)),
                failedV140Capture=dict(path=str(failed), sha256=sha(failed)))


def verify():
    original, sources = baseline(), installed_sources()
    proofs = evidence()
    paths = [INPUT/('src/'+name) for name in ('AFWNativeExecutionCapture.h', 'Main.cpp', 'AFWComputeReadObserver.h',
        'AFWNativeResourceObserver.h', 'AFWFinalColorHooks.h', 'AFWEngineEye.h', 'AFWUIShaderCapture.h', 'AFWInputLayoutMetadata.h')]
    paths += [INPUT/('tests/'+name) for name in ('AFWNativeExecutionTests.cpp', 'AFWNativeResourceTests.cpp', 'AFWCompactFeatureFixture.h')]
    paths += [Path(__file__), Path(__file__).with_name('afw_native_execution.py'),
              Path(__file__).with_name('finalize_afw_capture_activation_staging.py')]
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    files = []
    for path in paths:
        target = snapshots/path.name
        shutil.copyfile(path, target)
        files.append(dict(path=str(path), snapshot=str(target), sha256=sha(path)))
    binaries = [dict(path=str(path), sha256=sha(path)) for path in (INPUT/'build/vs/Release'/name for name in
        ('OpenCompositeInput.dll', 'OCUAFWNativeExecutionTests.exe', 'OCUAFWNativeResourceTests.exe'))]
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'],
        shaderFilesUnchanged=len(sources), proofs=proofs, sourceFiles=files, binaries=binaries,
        wholePipelineReady=False, performanceMeasured=False, gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, observerActivationRaceCovered=True, devices=2,
        historicalCameraVariantsPreserved=92, wholePipelineReady=False, performanceMeasured=False)))


def validate_receipt():
    report = read(BASE/'verification.json')
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    for item in report['sourceFiles']:
        assert sha(Path(item['path'])) == sha(Path(item['snapshot'])) == item['sha256']
    for item in report['binaries']:
        assert sha(Path(item['path'])) == item['sha256']
    assert evidence() == report['proofs']
    return dict(path=str(BASE/'verification.json'), sha256=sha(BASE/'verification.json'))


if __name__ == '__main__':
    verify()
