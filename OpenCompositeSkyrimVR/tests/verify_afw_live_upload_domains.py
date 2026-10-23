"""Verify V139 captured-upload adapters and bounded world-global observation.

Checks exact capture/code/upload/source identities and independently run GPU
fixtures. No live allocation, pipeline readiness or performance is qualified.
"""
from datetime import datetime
import json
from pathlib import Path
import shutil
import subprocess
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha
from verify_afw_native_execution_domains import RESOURCE_APIS
from qualify_afw_native_post import qualify
from resolve_afw_constant_epochs import resolve

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v139-live-upload-domains'


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def evidence():
    jobs = read(BASE/'post-upload-jobs.json')
    source = jobs['source']
    assert jobs == qualify(Path(source['capture']), Path(source['analysis']), Path(source['codeJobs']))
    assert jobs['sampledInvocations'] == 50 and jobs['uniqueCPUUploads'] == 11 and jobs['matchedConstantFields']
    assert not jobs['wholePipelineReady'] and not jobs['performanceMeasured'] and not jobs['originalResolutionChanged']
    declarations = read(BASE/'program-declarations.json')
    assert declarations['failures'] == 0 and len(declarations['programs']) == 193
    for job in read(BASE/'declaration-jobs.json'):
        assert sha(Path(job['path'])) == job['sha256']
    epochs = read(BASE/'constant-epochs.json')
    assert epochs == resolve(Path(source['capture']))
    assert epochs['counts']['resolvedFromUnchangedEpoch'] == 47094
    assert all(not r['liveRewriteQualified'] for r in epochs['references'])
    results = []
    for device in ('hardware', 'warp'):
        resource_path, post_path = BASE/f'resource-{device}.json', BASE/f'post-{device}.json'
        resource, post = read(resource_path), read(post_path)
        for result in (resource, post):
            assert result['passed'] and result['device'] == device and result['debugWarnings'] == 0
            assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assert resource['pixelsUnchanged'] == 1989
        for key in ('strippedBindingsRecovered', 'cpuSnapshotsExactWithRanges', 'gpuCopyInvalidatesCPUShadow',
                    'geometryStageObserved', 'cpuIndirectArgumentsObserved', 'gpuWrittenArgumentsExplicit',
                    'commandListBodyExplicitlyUnobserved', 'context1CPUUploadObserved', 'context1RectanglesPreserved',
                    'rareStageCodeSurvivesCreationChurn', 'namedGlobalUploadsOnLargeDraws',
                    'perDrawUploadsRemainExcluded', 'sameSlotUnrelatedLayoutExcluded'):
            assert resource[key], key
        assert all(resource['resourceOperations'][op] > 0 for op in RESOURCE_APIS)
        capture = Path(resource['capture'])
        rows = [json.loads(line) for line in (capture/'execution.jsonl').read_text(encoding='utf-8').splitlines()]
        summary = rows[-1]
        assert summary['event'] == 'summary' and not summary['failed']
        assert summary['namedGlobalSnapshots'] == 4 and summary['namedGlobalMissing'] == 0
        cpu_files = []
        for path in sorted((capture/'cpu-constants').glob('*.bin')):
            assert sha(path) == path.stem and 0 < path.stat().st_size <= 65536
            cpu_files.append(dict(path=str(path), sha256=sha(path), bytes=path.stat().st_size))
        for row in rows:
            if row['event'] != 'state':
                continue
            for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
                for binding in (row.get(stage) or {}).get('bindings', []):
                    content = binding.get('cpuContents', {})
                    if content.get('available'):
                        path = capture/'cpu-constants'/(content['sha256']+'.bin')
                        assert sha(path) == content['sha256'] and path.stat().st_size == content['bytes']
                        assert not content['gpuReadback'] and not content['namedLayoutInferred']
        assert post['pixelsCompared'] == 146299406 and post['capturedUploadCameraChecks'] == 100
        assert post['inverseOnlyEdgeDifferences'] > 0 and len(post['programs']) == 7
        assert all(post[key] for key in ('sharedUploadsPreserved', 'rangesRestored', 'oddMipViewsQualified', 'noLiveCompilation'))
        assert not post['realSceneContentQualified']
        expected = {p['sha256'] for p in jobs['programs']}
        assert {p['sha256'] for p in post['programs']} == expected
        results.append(dict(device=device, resourceResultSHA256=sha(resource_path), postResultSHA256=sha(post_path),
                            captureSHA256=sha(capture/'execution.jsonl'), cpuFiles=cpu_files))
    return results


def verify():
    original, sources = baseline(), installed_sources()
    results = evidence()
    subprocess.run([sys.executable, '-m', 'unittest', 'test_afw_constant_epochs'],
                   cwd=Path(__file__).parent, check=True, timeout=30)
    snapshots = BASE/'source-snapshots'
    snapshots.mkdir(exist_ok=True)
    paths = [INPUT/('src/'+name) for name in ('AFWCompactNativePost.h', 'AFWCompactConstantDomain.h',
        'AFWCompactWorkDomain.h', 'AFWCompactShaderBank.h', 'AFWShaderDeclarations.h',
        'AFWNativeExecutionCapture.h', 'AFWNativeResourceObserver.h', 'AFWEngineEye.h', 'Main.cpp')]
    paths += [INPUT/('tests/'+name) for name in ('AFWNativePostLeaseTests.cpp', 'AFWNativeResourceTests.cpp',
        'AFWNativeExecutionTests.cpp', 'AFWCompactFeatureFixture.h', 'AFWShaderDeclarationTests.cpp')]
    paths += [INPUT/'CMakeLists.txt', Path(__file__)]
    paths += [Path(__file__).with_name(name) for name in ('qualify_afw_native_post.py',
        'resolve_afw_constant_epochs.py', 'test_afw_constant_epochs.py', 'analyze_afw_native_execution.py')]
    files = []
    for path in paths:
        target = snapshots/path.name
        shutil.copyfile(path, target)
        files.append(dict(path=str(path), snapshot=str(target), sha256=sha(path)))
    binaries = [dict(path=str(path), sha256=sha(path)) for path in (
        INPUT/'build/vs/Release'/name for name in ('OpenCompositeInput.dll', 'OCUAFWNativePostLeaseTests.exe',
        'OCUAFWNativeResourceTests.exe', 'OCUAFWNativeExecutionTests.exe', 'OCUAFWShaderDeclarationTests.exe'))]
    data = [dict(path=str(BASE/name), sha256=sha(BASE/name)) for name in ('post-upload-jobs.json',
        'constant-epochs.json', 'program-declarations.json', 'declaration-jobs.json', 'execution-analysis.json')]
    report = dict(passed=True, verified=datetime.now().isoformat(), baseline=original['files'],
        installedShaderFilesUnchanged=len(sources), devices=results, sourceFiles=files, binaries=binaries, data=data,
        wholePipelineReady=False, performanceMeasured=False, deployed=False, gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, nativePostPrograms=7, capturedInvocations=50,
        namedGlobalObservationQualified=True, wholePipelineReady=False, performanceMeasured=False)))


def validate_receipt():
    report = read(BASE/'verification.json')
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    for item in report['sourceFiles']:
        assert sha(Path(item['path'])) == sha(Path(item['snapshot'])) == item['sha256']
    for item in report['binaries']+report['data']:
        assert sha(Path(item['path'])) == item['sha256']
    assert evidence() == report['devices']
    return dict(path=str(BASE/'verification.json'), sha256=sha(BASE/'verification.json'))


if __name__ == '__main__':
    verify()
