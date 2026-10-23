"""Verify bounded per-command capture and preserve immutable scene-draw proof."""
from copy import deepcopy
from datetime import datetime
import json
from pathlib import Path
import shutil
import subprocess
import sys
from afw_execution_records import command_state, STAGES
from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha
from qualify_afw_stereo_instance_domains import BASE as OBSERVED, CAPTURE

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v143-command-constants'


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def compression_proof():
    rows = [json.loads(line) for line in CAPTURE.read_text(encoding='utf-8').splitlines()]
    originals = {r['id']: r for r in rows if r['event'] == 'state'}
    stable, converted = {}, {}
    comparisons = 0
    for command in (r for r in rows if r['event'] == 'command'):
        original = originals[command['state']]
        binding = deepcopy(original)
        binding.pop('event')
        binding.pop('id')
        samples = []
        for stage in STAGES:
            for b in (binding.get(stage) or {}).get('bindings', []):
                if 'cpuContents' not in b:
                    continue
                sample = dict(stage=stage, slot=b['slot'], resource=b['resource'],
                    firstConstant=b['firstConstant'], constantCount=b['constantCount'], cpuContents=b.pop('cpuContents'))
                if 'cpuSnapshotScope' in b:
                    sample['cpuSnapshotScope'] = b.pop('cpuSnapshotScope')
                samples.append(sample)
        key = json.dumps(binding, sort_keys=True)
        if key not in stable:
            stable[key] = len(stable)+1
            converted[stable[key]] = binding
        rewritten = dict(command, state=stable[key], constantSamples=samples)
        restored = command_state(converted, rewritten)
        expected = dict(original)
        expected.pop('event')
        expected.pop('id')
        assert restored == expected, 'Snapshot/range/provenance lost during separation'
        comparisons += 1
    assert len(originals) == 12000 and len(stable) == 8258 and comparisons == 14463
    return dict(capture=str(CAPTURE), captureSHA256=sha(CAPTURE), oldBindingStates=len(originals),
        stableBindingStates=len(stable), commandSnapshotsReconstructedExactly=comparisons,
        fullCaptureComplete=False, wholePipelineReady=False)


def evidence():
    historical = read(OBSERVED/'verification.json')
    assert historical['passed'] and not historical['wholePipelineReady'] and not historical['performanceMeasured']
    for item in historical['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name != 'CMakeLists.txt':
            assert sha(Path(item['path'])) == item['sha256']
    assert sha(Path(historical['binary']['path'])) == historical['binary']['sha256']
    for item in historical['proofs']+historical['assets']:
        assert sha(Path(item['path'])) == item['sha256']
    assert sha(OBSERVED/'observed-instances.json') == historical['observedReportSHA256']
    proofs = []
    for device in ('hardware', 'warp'):
        execution, resource, churn = (read(BASE/f'{name}-{device}.json') for name in ('execution', 'resource', 'churn'))
        for result in (execution, resource, churn):
            assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
            assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assert execution['pixelsUnchanged'] == 663 and execution['commands'] == 4
        assert execution['observerActivationRaceCovered'] and execution['startupConstantUploadsRetained']
        assert execution['earlyDrawPixelsUnchanged'] == 221 and execution['failedInstallRejected'] == 3
        assert execution['handoffWorldFrames'] == 6 and execution['handoffMenuFrames'] == 4 and execution['handoffPixelsUnchanged'] == 3536
        assert resource['pixelsUnchanged'] == 1989 and resource['instancedBoneAndMaterialUploadsExact']
        assert resource['perCommandConstantSamples'] and resource['perDrawUploadsRemainExcluded'] and resource['sameSlotUnrelatedLayoutExcluded']
        assert churn['commands'] == churn['uniquePayloads'] == churn['uniqueCPUWrites'] == 12001
        assert churn['bindingStates'] == 1 and churn['stateLimitUnchanged'] == 12000 and churn['metadataBytes'] < 10*1024*1024
        captures = []
        for result in (execution, resource, churn):
            path = Path(result['capture'])/'execution.jsonl'
            records = [json.loads(line) for line in path.read_text(encoding='utf-8').splitlines()]
            assert records[0]['schema'] == 6 and not records[-1]['failed']
            states = {r['id']: r for r in records if r['event'] == 'state'}
            for command in (r for r in records if r['event'] == 'command'):
                resolved = command_state(states, command)
                for stage in STAGES:
                    for b in (resolved.get(stage) or {}).get('bindings', []):
                        content = b.get('cpuContents', {})
                        if content.get('available'):
                            payload = path.parent/'cpu-constants'/(content['sha256']+'.bin')
                            assert payload.stat().st_size == content['bytes'] and sha(payload) == content['sha256']
            captures.append(dict(path=str(path), sha256=sha(path)))
        proofs.append(dict(device=device, captures=captures, reports=[dict(path=str(BASE/f'{name}-{device}.json'),
            sha256=sha(BASE/f'{name}-{device}.json')) for name in ('execution', 'resource', 'churn')]))
    return dict(devices=proofs, historicalObservedInstanceProof=dict(path=str(OBSERVED/'verification.json'),
        sha256=sha(OBSERVED/'verification.json')), exactRepresentationProof=compression_proof())


def verify():
    original, sources = baseline(), installed_sources()
    proofs = evidence()
    subprocess.run([sys.executable, '-m', 'unittest', 'test_afw_execution_records', 'test_afw_constant_epochs'],
        cwd=Path(__file__).parent, check=True, timeout=30)
    paths = [INPUT/'src'/name for name in ('AFWNativeExecutionCapture.h', 'AFWNativeResourceObserver.h', 'Main.cpp',
        'AFWCompactSceneDraw.h', 'AFWCompactStereoInstances.h', 'AFWCompactShaderBank.h', 'AFWInputLayoutMetadata.h', 'AFWUIShaderCapture.h')]
    paths += [INPUT/'tests'/name for name in ('AFWNativeExecutionTests.cpp', 'AFWNativeResourceTests.cpp',
        'AFWCommandConstantTests.cpp', 'AFWExecutionFixtureRecords.h', 'AFWCompactFeatureFixture.h')]
    paths += [INPUT/'CMakeLists.txt', Path(__file__)]
    paths += [Path(__file__).with_name(name) for name in ('afw_execution_records.py', 'test_afw_execution_records.py',
        'test_afw_constant_epochs.py', 'resolve_afw_constant_epochs.py', 'analyze_afw_native_execution.py', 'afw_native_execution.py',
        'finalize_afw_command_constant_staging.py')]
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    files = []
    for path in paths:
        snapshot = snapshots/path.name
        shutil.copyfile(path, snapshot)
        files.append(dict(path=str(path), snapshot=str(snapshot), sha256=sha(path)))
    binaries = [dict(path=str(path), sha256=sha(path)) for path in (INPUT/'build/vs/Release'/name for name in
        ('OpenCompositeInput.dll', 'OCUAFWNativeExecutionTests.exe', 'OCUAFWNativeResourceTests.exe', 'OCUAFWCommandConstantTests.exe'))]
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'], installedSourcesUnchanged=len(sources),
        proofs=proofs, sourceFiles=files, binaries=binaries, wholePipelineReady=False, performanceMeasured=False, gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, devices=2, constantChurnCommandsPerDevice=12001, bindingStates=1,
        exactPriorCommandReconstructions=14463, historicalObservedPrograms=45, wholePipelineReady=False)))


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
