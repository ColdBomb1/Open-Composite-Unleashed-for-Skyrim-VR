"""Verify V138 offline execution/compact-post evidence; no game launch or deployment.

GPU fixtures are run separately. This receipt checks their exact binaries,
source snapshots, code references and captured CPU bytes, and deliberately
does not qualify the live graph, performance or real-scene borders.
"""
from datetime import datetime
import json
from pathlib import Path
import shutil

from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v138-execution-domains'
RESOURCE_APIS = ('Map', 'Unmap', 'CopySubresourceRegion', 'CopyResource', 'UpdateSubresource',
                 'ResolveSubresource', 'GenerateMips', 'ClearRenderTargetView',
                 'ClearUnorderedAccessViewUint', 'ClearUnorderedAccessViewFloat',
                 'ClearDepthStencilView', 'ExecuteCommandList', 'CopySubresourceRegion1',
                 'UpdateSubresource1', 'DiscardResource', 'DiscardView', 'ClearView', 'DiscardView1')


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def check_results():
    results = []
    for device in ('hardware', 'warp'):
        resource_path, post_path = BASE / f'resource-{device}.json', BASE / f'post-{device}.json'
        resource, post = read(resource_path), read(post_path)
        for result in (resource, post):
            assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
            assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assert resource['pixelsUnchanged'] == 1547
        assert all(resource[key] for key in ('strippedBindingsRecovered', 'cpuSnapshotsExactWithRanges',
                   'gpuCopyInvalidatesCPUShadow', 'geometryStageObserved', 'cpuIndirectArgumentsObserved',
                   'gpuWrittenArgumentsExplicit', 'commandListBodyExplicitlyUnobserved',
                   'context1CPUUploadObserved', 'context1RectanglesPreserved', 'rareStageCodeSurvivesCreationChurn'))
        assert all(resource['resourceOperations'][key] > 0 for key in RESOURCE_APIS)
        capture = Path(resource['capture'])
        cpu_files = []
        for path in sorted((capture / 'cpu-constants').glob('*.bin')):
            assert sha(path) == path.stem and 0 < path.stat().st_size <= 65536
            cpu_files.append(dict(path=str(path), sha256=sha(path), bytes=path.stat().st_size))
        assert cpu_files
        rows = [json.loads(line) for line in (capture / 'execution.jsonl').read_text(encoding='utf-8').splitlines()]
        assert rows[-1]['event'] == 'summary' and not rows[-1]['failed']
        for row in rows:
            if row['event'] != 'state':
                continue
            for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
                for binding in (row.get(stage) or {}).get('bindings', []):
                    content = binding.get('cpuContents', {})
                    if content.get('available'):
                        path = capture / 'cpu-constants' / (content['sha256'] + '.bin')
                        assert sha(path) == content['sha256'] and path.stat().st_size == content['bytes']
                        assert not content['gpuReadback'] and not content['namedLayoutInferred']
        assert post['pixelsCompared'] == 15791110 and post['nonuniformInteriorPixelsCompared'] > 12000000
        assert all(post[key] for key in ('nativeDimensionUploadsValidated', 'unrelatedConstantBytesPreserved',
                                        'changedCodeAndUnexpectedUploadsRejected'))
        assert not post['realSceneContentQualified']
        assert len(post['programs']) == 5
        for program in post['programs']:
            assert program['nativeBytecodeUnchanged']
            assert len(program['compactCameras']) == 2
            assert all(c['origin'] == [0, 0] and c['extent'] == [967, 1633] for c in program['compactCameras'])
            if program['role'] != 'copy_region':
                assert program['unwrittenPixelsWithNaiveNumthreads'] > 0
                assert program['nonuniformInteriorPixelsCompared'] > 3000000
                assert not program['cameraBoundaryContentQualified']
        results.append(dict(device=device, resourceResultSHA256=sha(resource_path), postResultSHA256=sha(post_path),
                            captureSHA256=sha(capture / 'execution.jsonl'), cpuFiles=cpu_files,
                            resource=resource, post=post))
    declarations = read(BASE / 'program-declarations.json')
    assert declarations['failures'] == 0 and len(declarations['programs']) == 195
    for job in read(BASE / 'declaration-jobs.json'):
        assert sha(Path(job['path'])) == job['sha256']
    for job in read(BASE / 'post-jobs.json'):
        assert sha(Path(job['path'])) == job['sha256']
    return results


def verify():
    original = baseline()
    sources = installed_sources()
    results = check_results()
    collector = read(BASE / 'collector-checks.json')
    assert collector['passed'] and len(collector['results']) == 6 and not collector['gameLaunched']
    analyzer = read(BASE / 'fixture-analysis.json')
    assert analyzer['reflectionGapPrograms'] == 0 and not analyzer['sampledPhasesComplete']
    assert len(analyzer['resourceOperations']) == 18 and not analyzer['wholePipelineReady']
    snapshots = BASE / 'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    paths = [INPUT / ('src/' + name) for name in (
        'AFWNativeExecutionCapture.h', 'AFWNativeResourceObserver.h', 'AFWShaderDeclarations.h',
        'AFWCompactConstantDomain.h', 'AFWCompactWorkDomain.h', 'AFWEngineEye.h', 'Main.cpp')]
    paths += [INPUT / ('tests/' + name) for name in ('AFWNativeResourceTests.cpp', 'AFWNativeCompactPostTests.cpp',
                                                  'AFWShaderDeclarationTests.cpp', 'AFWCompactFeatureFixture.h')]
    paths += [INPUT / 'CMakeLists.txt', Path(__file__), Path(__file__).with_name('analyze_afw_native_execution.py')]
    files = []
    for path in paths:
        target = snapshots / path.name
        shutil.copyfile(path, target)
        files.append(dict(path=str(path), snapshot=str(target), sha256=sha(path)))
    binaries = [dict(path=str(path), sha256=sha(path)) for path in (
        INPUT / 'build/vs/Release' / name for name in ('OCUAFWNativeResourceTests.exe',
        'OCUAFWNativeCompactPostTests.exe', 'OCUAFWShaderDeclarationTests.exe', 'OpenCompositeInput.dll'))]
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'],
                  installedShaderFilesUnchanged=len(sources), devices=results, sourceFiles=files, binaries=binaries,
                  declarationsSHA256=sha(BASE / 'program-declarations.json'),
                  collectorChecksSHA256=sha(BASE / 'collector-checks.json'), analyzerFixtureSHA256=sha(BASE / 'fixture-analysis.json'),
                  wholePipelineReady=False, performanceMeasured=False, deployed=False, gameLaunched=False)
    (BASE / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, devices=2, nativePostPrograms=5, declaredPrograms=195,
                          resourceAPIs=18, wholePipelineReady=False, performanceMeasured=False)))


def validate_receipt():
    report = read(BASE / 'verification.json')
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    assert sha(BASE / 'program-declarations.json') == report['declarationsSHA256']
    assert sha(BASE / 'collector-checks.json') == report['collectorChecksSHA256']
    assert sha(BASE / 'fixture-analysis.json') == report['analyzerFixtureSHA256']
    for item in report['sourceFiles']:
        assert sha(Path(item['path'])) == sha(Path(item['snapshot'])) == item['sha256']
    for item in report['binaries']:
        assert sha(Path(item['path'])) == item['sha256']
    current = check_results()
    assert current == report['devices'], 'Offline fixture results changed after verification'
    return dict(path=str(BASE / 'verification.json'), sha256=sha(BASE / 'verification.json'))


if __name__ == '__main__':
    verify()
