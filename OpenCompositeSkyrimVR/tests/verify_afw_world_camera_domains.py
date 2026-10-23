"""Verify bounded IA observation, stereo-instance leases and actual camera bank."""
from datetime import datetime
import json
from pathlib import Path
import shutil
import subprocess
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha
from verify_afw_native_execution_domains import RESOURCE_APIS
from qualify_afw_world_camera_domains import qualify
from prepare_afw_world_camera_replay import BASE, REPLAY


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def evidence():
    world = read(BASE/'world-camera-analysis.json')
    assert world == json.loads(json.dumps(qualify(Path(world['capture']))))
    summary = world['sourceSummary']
    assert summary['commands'] == 30928 and summary['resourceOperations'] == 121803
    assert summary['namedGlobalSnapshots'] == 91555 and not summary['namedGlobalMissing']
    assert summary['cpuConstantBytes'] == 462512 and not summary['cpuConstantMissing']
    assert summary['phaseFrames'] == [0, 2, 6, 6, 4] and not summary['failed']
    assert len(world['stereoVertexPrograms']) == 46 and sum(p['draws'] for p in world['stereoVertexPrograms']) == 15127
    assert world['cpuPayloadsVerified'] == 101 and not world['nativeGameLayoutsQualified']
    jobs = read(BASE/'camera-job.json')
    results = [json.loads(line) for line in (BASE/'camera-results.jsonl').read_text(encoding='utf-8').splitlines()]
    expected = {r['ordinal']: r for r in jobs['requests']}
    assert len(expected) == len(results) == 46
    assert {r['nativeSHA256'] for r in jobs['requests']} == {p['sha256'] for p in world['stereoVertexPrograms']}
    code_files = []
    for row in results:
        request = expected.pop(row['ordinal'])
        assert row['recipe'] == request['recipe'] and not row['liveReady'] and 'error' not in row
        assert row['native']['matched'] and row['native']['nativeSHA256'] == row['native']['reproducedSHA256'] == request['nativeSHA256']
        assert sha(Path(request['nativeBytecodeFile'])) == request['nativeSHA256']
        assert [v['eye'] for v in row['variants']] == [0, 1]
        for variant in row['variants']:
            path = Path(variant['bytecodeFile'])
            assert variant['compiled'] and variant['compatibleABI']
            assert sha(path) == variant['sha256'] and path.stat().st_size == variant['bytes']
            code_files.append(dict(path=str(path), sha256=sha(path)))
    assert not expected
    proofs = []
    for device in ('hardware', 'warp'):
        resource, instances, bank, execution = (read(BASE/f'{name}-{device}.json') for name in ('resource', 'instances', 'bank', 'execution'))
        for result in (resource, instances, bank, execution):
            assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
            assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assert resource['pixelsUnchanged'] == 1989
        for name in ('instancedGeometryUploadsExact', 'inputAssemblerBindingsExact', 'missedLayoutCreationExplicit',
                     'namedGlobalUploadsOnLargeDraws', 'sameSlotUnrelatedLayoutExcluded', 'perDrawUploadsRemainExcluded'):
            assert resource[name]
        assert all(resource['resourceOperations'][op] > 0 for op in RESOURCE_APIS)
        capture = Path(resource['capture'])/'execution.jsonl'
        rows = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
        assert rows[0]['schema'] == 5
        end = rows[-1]
        assert not end['failed'] and end['geometrySnapshots'] == 3 and not end['geometryMissing']
        assert end['namedGlobalSnapshots'] == 6 and not end['namedGlobalMissing']
        assert end['layoutSnapshots'] == 2 and end['layoutMissing'] == 1
        for path in (capture.parent/'cpu-constants').glob('*.bin'):
            assert sha(path) == path.stem
        assert instances['cases'] == 24 and instances['objectsPreserved'] == 96 and instances['pixelsCompared'] == 452568
        assert instances['singleCameraWorkRatio'] == .5 and instances['nativeIAVertices'] == instances['compactIAVerticesBothCameraTests'] == 504
        assert instances['negativeControlPixelDifferences'] == 708 and instances['rejections'] == 228
        assert instances['firstInstancePreserved'] and instances['nativeLayoutRestored'] and instances['noLiveCompilation']
        assert bank['nativePrograms'] == 46 and bank['cachedVariants'] == 92 and bank['cachedCodeBytes'] == 451712
        assert bank['qualifiedSelections'] == 184 and bank['sourceTreeSHA256'] == 'de34cafb706f409129b633fe35dd77701f4e882dd1f3f4011827631bba273dbc'
        assert bank['persistentCacheRoundTrip'] and bank['changedSourcesAndRecipesInvalidateCache'] and bank['noLiveCompilation']
        assert not bank['realSceneContentQualified'] and not bank['nativeGameLayoutsQualified']
        assert execution['pixelsUnchanged'] == 663 and execution['commands'] == 4 and execution['handoffPixelsUnchanged'] == 3536
        proofs.append(dict(device=device, files=[dict(path=str(BASE/f'{name}-{device}.json'), sha256=sha(BASE/f'{name}-{device}.json'))
            for name in ('resource', 'instances', 'bank', 'execution')], resourceCaptureSHA256=sha(capture)))
    # V139's post adapter has not changed. Retain historical immutable evidence
    # without trying to revalidate its superseded observer/DLL as current code.
    previous_path = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v139-live-upload-domains/verification.json'
    previous = read(previous_path)
    unchanged = {'AFWCompactNativePost.h', 'AFWCompactConstantDomain.h', 'AFWCompactWorkDomain.h',
                 'AFWCompactShaderBank.h', 'AFWShaderDeclarations.h', 'AFWNativePostLeaseTests.cpp'}
    for item in previous['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name in unchanged:
            assert sha(Path(item['path'])) == item['sha256']
            unchanged.remove(Path(item['path']).name)
    assert not unchanged
    for device in previous['devices']:
        post = previous_path.parent/f"post-{device['device']}.json"
        assert sha(post) == device['postResultSHA256']
    return dict(devices=proofs, cameraCode=code_files, historicalPostProof=dict(path=str(previous_path), sha256=sha(previous_path)))


def verify():
    original, sources = baseline(), installed_sources()
    proofs = evidence()
    subprocess.run([sys.executable, '-m', 'unittest', 'test_afw_constant_epochs'], cwd=Path(__file__).parent, check=True, timeout=30)
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    paths = [INPUT/('src/'+name) for name in ('AFWCompactStereoInstances.h', 'AFWInputLayoutMetadata.h', 'AFWCompactShaderBank.h',
        'AFWCompactWorkDomain.h', 'AFWNativeExecutionCapture.h', 'AFWNativeResourceObserver.h', 'AFWUIShaderCapture.h', 'AFWEngineEye.h', 'Main.cpp')]
    paths += [INPUT/('tests/'+name) for name in ('AFWCompactStereoInstanceTests.cpp', 'AFWWorldCameraBankTests.cpp',
        'AFWCompactCatalogReplay.cpp', 'AFWNativeResourceTests.cpp', 'AFWNativeExecutionTests.cpp', 'AFWCompactFeatureFixture.h')]
    paths += [INPUT/'CMakeLists.txt', Path(__file__)]
    paths += [Path(__file__).with_name(name) for name in ('afw_native_execution.py', 'qualify_afw_world_camera_domains.py',
        'prepare_afw_world_camera_replay.py', 'analyze_afw_native_execution.py', 'resolve_afw_constant_epochs.py', 'test_afw_constant_epochs.py')]
    files = []
    for path in paths:
        target = snapshots/path.name
        shutil.copyfile(path, target)
        files.append(dict(path=str(path), snapshot=str(target), sha256=sha(path)))
    binaries = [dict(path=str(path), sha256=sha(path)) for path in (INPUT/'build/vs/Release'/name for name in
        ('OpenCompositeInput.dll', 'OCUAFWNativeExecutionTests.exe', 'OCUAFWNativeResourceTests.exe',
         'OCUAFWCompactStereoInstanceTests.exe', 'OCUAFWWorldCameraBankTests.exe', 'OCUAFWCompactCatalogReplay.exe'))]
    data = [dict(path=str(BASE/name), sha256=sha(BASE/name)) for name in ('world-camera-analysis.json', 'camera-job.json', 'camera-results.jsonl')]
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'], installedShaderFilesUnchanged=len(sources),
        proofs=proofs, sourceFiles=files, binaries=binaries, data=data, wholePipelineReady=False, performanceMeasured=False, deployed=False, gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, nativeWorldVertexPrograms=46, cachedCameraVariants=92, instancingPixelComparisonsPerDevice=452568,
        singleCameraVertexWorkRatio=.5, wholePipelineReady=False, performanceMeasured=False)))


def validate_receipt():
    report = read(BASE/'verification.json')
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    for item in report['sourceFiles']:
        assert sha(Path(item['path'])) == sha(Path(item['snapshot'])) == item['sha256']
    for item in report['binaries']+report['data']:
        assert sha(Path(item['path'])) == item['sha256']
    assert evidence() == report['proofs']
    return dict(path=str(BASE/'verification.json'), sha256=sha(BASE/'verification.json'))


if __name__ == '__main__':
    verify()
