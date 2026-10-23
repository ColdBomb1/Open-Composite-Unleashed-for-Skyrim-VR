"""Freeze scoped scene-draw checks with actual V143 animation/material data."""
from datetime import datetime
import json
from pathlib import Path
import shutil

from qualify_afw_observed_scene_constants import BASE, CAPTURE, qualify
from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha


def verify():
    original, sources = baseline(), installed_sources()
    observed_path = BASE / 'observed-instances.json'
    observed = json.loads(observed_path.read_text(encoding='utf-8'))
    assert observed == json.loads(json.dumps(qualify()))
    assert observed['stereoDraws'] == 9862 and observed['stereoPrograms'] == 45
    assert observed['layoutProgramPairs'] == 265 and observed['distinctShaderLayoutPairs'] == 54
    assert len(observed['closedWorldFrames']) == 6 and observed['excludedOpenFrameCommands'] == 1732
    assert observed['currentPreviousBonePairsDiffer'] == 417
    assert observed['distinctObservedUploads']['BonesBuffer'] == 507
    assert observed['distinctObservedUploads']['PreviousBonesBuffer'] == 293
    assert not observed['fullCaptureComplete'] and not observed['menuQualified']
    old = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v142-observed-instances/verification.json'
    prior = json.loads(old.read_text(encoding='utf-8'))
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name != 'CMakeLists.txt':
            assert sha(Path(item['path'])) == item['sha256']
    assert sha(Path(prior['binary']['path'])) == prior['binary']['sha256']
    for item in prior['proofs'] + prior['assets']:
        assert sha(Path(item['path'])) == item['sha256']
    assets = {str(CAPTURE): sha(CAPTURE)}
    for case in observed['cases']:
        assets[case['nativeBytecodeFile']] = case['nativeSHA256']
        for variant in case['variants']:
            assets[variant['bytecodeFile']] = variant['sha256']
        for upload in case['uploads']:
            if upload['bound']:
                assets[upload['file']] = upload['sha256']
    for file, digest in assets.items():
        assert sha(Path(file)) == digest
    proofs = []
    for device in ('hardware', 'warp'):
        path = BASE / f'{device}.json'
        result = json.loads(path.read_text(encoding='utf-8'))
        assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
        assert result['programs'] == 45 and result['layoutProgramPairs'] == 265 and result['cases'] == 1060
        assert result['comparedComponents'] == 466872 and result['capturedUploads'] == 1072
        assert result['actualUploadNames']['BonesBuffer'] == 78
        assert result['actualUploadNames']['PreviousBonesBuffer'] == 36
        assert result['syntheticUnobservedBuffers'] == 235 and result['nativeNullBuffers'] == 66
        assert result['nativeIAVertices'] == result['compactIAVerticesBothCameraTests'] == 22260
        assert result['singleCameraIARatio'] == .5 and 0 < result['singleCameraVSInvocationRatio'] <= .5
        assert result['negativeControls'] == 96 and result['negativeControlComponentDifferences'] > 17000
        assert result['rejections'] == 5300 and result['observedNullBindingsPreserved']
        assert result['sceneLeaseRestoresNativeVSAndIA'] and result['noShaderCompilation']
        assert not result['realScenePixelsQualified'] and not result['wholePipelineReady'] and not result['performanceMeasured']
        assert [(r['nativeSHA256'], r['exampleFrame'], r['exampleOrder']) for r in result['details']] == [
            (r['nativeSHA256'], r['exampleFrame'], r['exampleOrder']) for r in observed['cases']]
        proofs.append(dict(path=str(path), sha256=sha(path), device=device))
    paths = [INPUT / 'src' / name for name in ('AFWCompactSceneDraw.h', 'AFWCompactStereoInstances.h',
             'AFWInputLayoutMetadata.h', 'AFWCompactShaderBank.h', 'AFWCompactWorkDomain.h', 'AFWUIShaderCapture.h')]
    paths += [INPUT / 'tests/AFWObservedSceneConstantsTests.cpp', INPUT / 'tests/AFWCompactFeatureFixture.h',
              INPUT / 'CMakeLists.txt', Path(__file__), Path(__file__).with_name('qualify_afw_observed_scene_constants.py'),
              Path(__file__).with_name('afw_execution_records.py')]
    snapshots = BASE / 'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    files = []
    for path in paths:
        snapshot = snapshots / path.name
        shutil.copyfile(path, snapshot)
        files.append(dict(path=str(path), snapshot=str(snapshot), sha256=sha(path)))
    exe = INPUT / 'build/vs/Release/OCUAFWObservedSceneConstantsTests.exe'
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'],
        installedSourcesUnchanged=len(sources), proofs=proofs, sourceFiles=files,
        binary=dict(path=str(exe), sha256=sha(exe)), assets=[dict(path=p, sha256=s) for p, s in sorted(assets.items())],
        observedReportSHA256=sha(observed_path), priorObservedProof=dict(path=str(old), sha256=sha(old)),
        captureComplete=False, menuQualified=False, wholePipelineReady=False, performanceMeasured=False,
        deployed=False, gameLaunched=False)
    (BASE / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, devices=2, programs=45, actualUploadsPerDevice=1072,
                         comparedComponentsPerDevice=466872, wholePipelineReady=False, performanceMeasured=False)))


if __name__ == '__main__':
    verify()
