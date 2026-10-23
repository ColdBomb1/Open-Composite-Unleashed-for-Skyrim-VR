"""Preserve scoped native shader/IA integration evidence, never live readiness."""
from datetime import datetime
import json
from pathlib import Path
import shutil
from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha
from qualify_afw_stereo_instance_domains import BASE, qualify


def verify():
    original, sources = baseline(), installed_sources()
    observed = json.loads((BASE/'observed-instances.json').read_text(encoding='utf-8'))
    assert observed == json.loads(json.dumps(qualify()))
    assert observed['stereoDraws'] == 6124 and observed['stereoPrograms'] == 45
    assert observed['layoutProgramPairs'] == 52 and observed['inputLayouts'] == 24
    assert not observed['fullCaptureComplete'] and observed['excludedOpenFrameCommands'] == 2439
    assets = {}
    for case in observed['cases']:
        assets[case['nativeBytecodeFile']] = case['nativeSHA256']
        for variant in case['variants']:
            assets[variant['bytecodeFile']] = variant['sha256']
        for upload in case['uploads']:
            assets[upload['file']] = upload['sha256']
    for path, digest in assets.items():
        assert sha(Path(path)) == digest
    proofs = []
    for device in ('hardware', 'warp'):
        path = BASE/f'{device}.json'
        result = json.loads(path.read_text(encoding='utf-8'))
        assert result['passed'] and result['device'] == device and not result['debugWarnings']
        assert result['programs'] == 45 and result['layoutProgramPairs'] == 52 and result['cases'] == 208
        assert result['comparedComponents'] == 91560 and result['capturedUploads'] == 129
        assert result['syntheticMaterialOrBoneBuffers'] == 145
        assert result['nativeIAVertices'] == result['compactIAVerticesBothCameraTests'] == 4368
        assert result['nativeVSInvocations'] == 4368 and result['compactVSInvocationsBothCameraTests'] <= 4368
        assert result['singleCameraIARatio'] == .5 and 0 < result['singleCameraVSInvocationRatio'] <= .5
        assert result['negativeControls'] == 16 and result['negativeControlComponentDifferences'] == 2736
        assert result['rejections'] == 1040 and result['sceneLeaseRestoresNativeVSAndIA']
        assert result['alternatingCameraBankFrames'] and result['noShaderCompilation']
        assert result['syntheticVertexAndInstanceData'] and not result['realScenePixelsQualified']
        assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assert [d['nativeSHA256'] for d in result['details']] == [c['nativeSHA256'] for c in observed['cases']]
        proofs.append(dict(path=str(path), sha256=sha(path), device=device))
    paths = [INPUT/'src'/name for name in ('AFWCompactSceneDraw.h', 'AFWCompactStereoInstances.h',
        'AFWInputLayoutMetadata.h', 'AFWCompactShaderBank.h', 'AFWCompactWorkDomain.h', 'AFWUIShaderCapture.h')]
    paths += [INPUT/'tests/AFWObservedStereoInstancesTests.cpp', INPUT/'tests/AFWCompactFeatureFixture.h',
              INPUT/'CMakeLists.txt', Path(__file__), Path(__file__).with_name('qualify_afw_stereo_instance_domains.py')]
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    files = []
    for path in paths:
        snapshot = snapshots/path.name
        shutil.copyfile(path, snapshot)
        files.append(dict(path=str(path), snapshot=str(snapshot), sha256=sha(path)))
    exe = INPUT/'build/vs/Release/OCUAFWObservedStereoInstancesTests.exe'
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'],
        installedSourcesUnchanged=len(sources), proofs=proofs, sourceFiles=files,
        binary=dict(path=str(exe), sha256=sha(exe)), assets=[dict(path=p, sha256=s) for p, s in sorted(assets.items())],
        observedReportSHA256=sha(BASE/'observed-instances.json'),
        wholePipelineReady=False, performanceMeasured=False, deployed=False, gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, devices=2, observedPrograms=45, layoutProgramPairs=52,
        componentsPerDevice=91560, wholePipelineReady=False, performanceMeasured=False)))


if __name__ == '__main__':
    verify()
