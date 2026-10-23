"""Reconcile offline native/camera replay evidence; never change the game.

An exact compiler recipe or compatible shader ABI is not execution coverage,
correct compact dispatch dimensions, or permission to open a readiness domain.
"""
import argparse
from collections import Counter
from datetime import datetime
import json
from pathlib import Path
import shutil

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def rows(path):
    with path.open(encoding='utf-8') as source:
        return [json.loads(line) for line in source]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('artifact', type=Path)
    args = parser.parse_args()
    capture, artifact = args.capture.resolve(), args.artifact.resolve()
    original_baseline = baseline()
    sources = installed_sources()
    job, results = read(capture / 'all-replay-job.json'), rows(capture / 'all-replay-results.jsonl')
    expected = {r['ordinal']: r for r in job['requests']}
    assert len(expected) == len(job['requests']) == len(results)
    seen = set()
    for result in results:
        ordinal = result['ordinal']
        assert ordinal in expected and ordinal not in seen
        seen.add(ordinal)
        record = expected[ordinal]
        assert result['compiled'] and result['matched']
        assert result['nativeSHA256'] == result['reproducedSHA256'] == record['nativeSHA256']
        assert result['path'] == record['recipe']['path'] and result['profile'] == record['recipe']['profile']
    analysis = read(capture / 'all-catalog-analysis.json')
    assert analysis['distinctCompilerRecipes'] == len(results)
    camera_job, camera_results = read(artifact / 'camera-job.json'), rows(artifact / 'camera-results.jsonl')
    camera_expected = {r['ordinal']: r for r in camera_job['requests']}
    assert len(camera_expected) == len(camera_results)
    seen.clear()
    compiled, compatible = Counter(), Counter()
    rejected = []
    for result in camera_results:
        ordinal = result['ordinal']
        assert ordinal in camera_expected and ordinal not in seen
        seen.add(ordinal)
        record = camera_expected[ordinal]
        assert result['recipe'] == record['recipe'] and result['liveReady'] is False
        assert result['native']['matched'] and result['native']['reproducedSHA256'] == record['nativeSHA256']
        assert 'error' not in result and [v['eye'] for v in result['variants']] == [0, 1]
        for variant in result['variants']:
            assert isinstance(variant['compiled'], bool) and isinstance(variant['compatibleABI'], bool)
            compiled[variant['eye']] += variant['compiled']
            compatible[variant['eye']] += variant['compatibleABI']
            if not variant['compiled'] or not variant['compatibleABI']:
                rejected.append(dict(ordinal=ordinal, path=record['recipe']['path'], eye=variant['eye'],
                                     compiled=variant['compiled'], compatibleABI=variant['compatibleABI'], error=variant.get('error')))
    for source in read(artifact / 'camera-sources/shader-domain-manifest.json')['nativeFiles']:
        assert sha(capture / 'staged/native' / source['path']) == source['sha256']
    assert not (GAME / 'Data/SKSE/Plugins/AFWCompactPreflight.json').exists()
    cs = GAME / 'Data/SKSE/Plugins/CommunityShaders.dll'
    assert sha(cs) == '6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'
    tracked = [Path(__file__), ROOT / 'OpenCompositeSkyrimVR/tests/analyze_afw_native_catalog.py',
               ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
               INPUT / 'tests/AFWCompactCatalogReplay.cpp', INPUT / 'src/AFWNativeCatalogReplay.h',
               INPUT / 'src/AFWCompactShaderBank.h', INPUT / 'CMakeLists.txt']
    snapshots = artifact / 'replay-source-snapshots'
    snapshots.mkdir(exist_ok=True)
    source_receipts = []
    for index, path in enumerate(tracked):
        dest = snapshots / f'{index:02}-{path.name}'
        shutil.copyfile(path, dest)
        source_receipts.append(dict(path=str(path.relative_to(ROOT)), sha256=sha(path), snapshot=str(dest.relative_to(artifact))))
    for name in ('v133-input-build.log', 'v133-all-native-replay.txt', 'v133-camera-replay-build.log', 'v133-camera-replay.txt'):
        shutil.copyfile(INPUT / 'build' / name, artifact / name)
    assert 'OpenCompositeInput.vcxproj ->' in (artifact / 'v133-input-build.log').read_text(encoding='utf-8-sig')
    report = dict(verifiedEvidence=True, generatedAt=datetime.now().astimezone().isoformat(),
                  catalogSHA256=analysis['catalogSHA256'], allNativeRequests=len(results), allNativeMatched=len(results),
                  capturedObservations=analysis['events']['shader_recipe'], uniqueNativeDXBC=len(analysis['bytecodes']),
                  allReplayJobSHA256=sha(capture / 'all-replay-job.json'), allReplayResultsSHA256=sha(capture / 'all-replay-results.jsonl'),
                  nativeReplayExecutableSHA256=sha(INPUT / 'build/vs/Release/OCUAFWNativeCatalogReplay.exe'),
                  cameraRecipes=len(camera_results), cameraVariantCompiled=dict(compiled), cameraCompatibleABI=dict(compatible),
                  cameraRejections=rejected, cameraJobSHA256=sha(artifact / 'camera-job.json'),
                  cameraResultsSHA256=sha(artifact / 'camera-results.jsonl'),
                  cameraReplayExecutableSHA256=sha(INPUT / 'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),
                  inputPluginBuildPassed=True, inputPluginBuiltSHA256=sha(INPUT / 'build/vs/Release/OpenCompositeInput.dll'),
                  installedShaderFilesUnchanged=len(sources), baselineCS=sha(cs), baseline=original_baseline['files'],
                  sourceSnapshots=source_receipts, compactAllocated=False, readinessMask=0, newDLLDeployed=False,
                  gameLaunched=False, fullExecutionCoverageProven=False, performanceSavingsMeasured=False,
                  limitations=['Native qualification covers captured compiler recipes; not all shaders executed in the native renderer.',
                               'Camera ABI checks cover bound resources and active CB field layouts. Geometry, dispatch, histories and pixels remain unqualified.',
                               'Unmapped/original engine paths and the full 1.7.2 feature graph still require integration.',
                               'Original CS retained. Rebuilt renderer differs in 12 PDB-proven source files.',
                               'No live visual fix or whole-pipeline readiness is established by this offline result.'])
    assert installed_sources() == sources and baseline() == original_baseline
    (artifact / 'catalog-replay-verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: report[k] for k in ('verifiedEvidence', 'allNativeMatched', 'cameraRecipes', 'cameraVariantCompiled',
                                           'cameraCompatibleABI', 'cameraRejections', 'compactAllocated', 'readinessMask', 'newDLLDeployed')}))


if __name__ == '__main__':
    main()
