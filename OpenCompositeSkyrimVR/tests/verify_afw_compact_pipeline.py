"""Freeze the scoped shader/raster proofs, without granting live readiness."""
from datetime import datetime
import json
from pathlib import Path
import shutil

from qualify_afw_compact_pipeline import BASE, qualify
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def verify():
    original, sources = baseline(), installed_sources()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == '6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'
    job = read(BASE/'pipeline-job.json')
    assert job == json.loads(json.dumps(qualify()))
    assert job['nativePrograms'] == 151 and job['compactVariants'] == 302
    assert job['catalogRecipeReplays'] == 379 and len(job['sceneCases']) == 262
    assert job['capturedSharedUploadCases'] == 178
    assets = {}
    for name in ('camera-job.json', 'pipeline-job.json', 'camera-results.jsonl', 'pipeline-inventory.json'):
        path = BASE/name
        assets[str(path)] = sha(path)
    compiler = Path('C:/Windows/System32/d3dcompiler_47.dll')
    assert sha(compiler) == job['compilerSHA256']
    assets[str(compiler)] = sha(compiler)
    replay = INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'
    assets[str(replay)] = sha(replay)
    source = read(BASE/'camera-job.json')
    for name, digest in source['sources'].items():
        path = Path(job['nativeSource'])/name
        assert sha(path) == digest
        assets[str(path)] = digest
    manifest_path = Path(job['overlaySource']).parent/'shader-domain-manifest.json'
    manifest = read(manifest_path)
    assets[str(manifest_path)] = sha(manifest_path)
    for row in manifest['overlayFiles']:
        path = Path(job['overlaySource'])/row['path']
        assert sha(path) == row['sha256']
        assets[str(path)] = row['sha256']
    for row in read(BASE/'pipeline-inventory.json')['captures']:
        assert sha(Path(row['path'])) == row['sha256']
        assets[row['path']] = row['sha256']
    for program in job['programs']:
        assets[program['nativeBytecodeFile']] = program['nativeSHA256']
        for variant in program['variants']:
            assets[variant['bytecodeFile']] = variant['sha256']
        for sample in program['samples']:
            assets[sample['cpuPath']] = sample['cpuSHA256']
    for name, digest in assets.items():
        assert sha(Path(name)) == digest
    proofs = []
    for device in ('hardware', 'warp'):
        path = BASE/f'{device}.json'
        result = read(path)
        assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
        expected = dict(programs=151, cacheLoads=302, sharedDimensionPrograms=40,
            capturedSharedLeases=356, capturedBytesCompared=250624, jointSceneLeases=524,
            negativeChecks=1952, nonzeroRangedLeases=4, alreadyCompactBindingsRetained=4)
        assert all(result[k] == v for k, v in expected.items())
        for key in ('depthRangePreserved', 'nativeStateRestored', 'originalUploadsUnchanged', 'noLiveCompilation'):
            assert result[key]
        for key in ('wholePipelineReady', 'realScenePixelsQualified', 'liveOwnershipQualified', 'performanceMeasured'):
            assert not result[key]
        proofs.append(dict(path=str(path), sha256=sha(path)))
    paths = [INPUT/'src'/name for name in ('AFWCompactSharedDimensions.h', 'AFWCompactRasterPass.h',
        'AFWCompactSceneDraw.h', 'AFWCompactStereoInstances.h', 'AFWCompactConstantDomain.h',
        'AFWCompactWorkDomain.h', 'AFWCompactShaderBank.h', 'AFWInputLayoutMetadata.h', 'AFWUIShaderCapture.h')]
    paths += [INPUT/'tests/AFWCompactPipelineTests.cpp', INPUT/'tests/AFWCompactFeatureFixture.h', INPUT/'CMakeLists.txt',
        Path(__file__), Path(__file__).with_name('prepare_afw_compact_pipeline.py'),
        Path(__file__).with_name('qualify_afw_compact_pipeline.py'), Path(__file__).with_name('afw_execution_records.py')]
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    files = []
    for path in paths:
        snapshot = snapshots/path.name
        shutil.copyfile(path, snapshot)
        files.append(dict(path=str(path), snapshot=str(snapshot), sha256=sha(path)))
    binary = INPUT/'build/vs/Release/OCUAFWCompactPipelineTests.exe'
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'],
        installedSourcesUnchanged=len(sources), sourceFiles=files, proofs=proofs,
        binary=dict(path=str(binary), sha256=sha(binary)), assets=[dict(path=p, sha256=s) for p, s in sorted(assets.items())],
        wholePipelineReady=False, realScenePixelsQualified=False, liveOwnershipQualified=False,
        performanceMeasured=False, deployed=False, gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, devices=2, programs=151, sceneLeasesPerDevice=524,
        alreadyCompactBindingsRetainedPerDevice=4, wholePipelineReady=False, performanceMeasured=False)))


def validate_receipt():
    path = BASE/'verification.json'
    report = read(path)
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    for item in report['sourceFiles']:
        assert sha(Path(item['path'])) == sha(Path(item['snapshot'])) == item['sha256']
    for item in report['proofs']+report['assets']+[report['binary']]:
        assert sha(Path(item['path'])) == item['sha256']
    return dict(path=str(path), sha256=sha(path))


if __name__ == '__main__':
    verify()
