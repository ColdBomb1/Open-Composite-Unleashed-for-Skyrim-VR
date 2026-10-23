"""Batch actual feature-shader and view-domain checks without a headset run.

Freezes only the 150 source/include files in a fresh workspace directory.
Does not launch Skyrim, deploy shaders/binaries or change its ShaderCache.
"""
from datetime import datetime
import json
from pathlib import Path
import subprocess
import sys

from verify_afw_compact_boundaries import baseline, installed_sources, sha, values, ROOT, INPUT, GAME


def run(command, output):
    result = subprocess.run([str(item) for item in command], capture_output=True, text=True, timeout=60)
    output.write_text(result.stdout + result.stderr, encoding='utf-8')
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def main():
    before_sources, before_baseline = installed_sources(), baseline()
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v126-compact-features' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    staged = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', staged], out / 'staging.txt')
    manifest = json.loads((staged / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == before_sources
    assert manifest['deployed'] is False and manifest['liveReady'] is False
    assert len(manifest['overlayFiles']) == 15
    for entry in manifest['overlayFiles']:
        assert sha(staged / 'overlay' / entry['path']) == entry['sha256']
    feature_exe = INPUT / 'build/vs/Release/OCUAFWCompactFeatureTests.exe'
    domain_exe = INPUT / 'build/vs/Release/OCUAFWCompactDomainTests.exe'
    feature_runs, domain_runs = [], []
    cache = out / 'shader-cache'
    for device in ('hardware', 'warp'):
        text = run([feature_exe, staged, device], out / f'features-{device}.txt')
        result = values(next(line for line in text.splitlines() if line.startswith('COMPACT FEATURES PASS')))
        assert result['featurePairs'] == '21' and result['gpuDispatches'] == '60' and result['gpuRasterDraws'] == '30'
        for flag in ('nativeBytecodeUnchanged', 'resourcesABI', 'sourceEffectsRetained', 'absentPartnerRejected',
                     'actualViewMipExtents', 'reflectedThreadGroups', 'noD3DWarnings'):
            assert result[flag] == '1'
        feature_runs.append(result)
        text = run([domain_exe, staged, device, cache], out / f'coordinates-materials-bank-{device}.txt')
        result = values(next(line for line in text.splitlines() if line.startswith('COMPACT DOMAIN PASS')))
        bank = values(next(line for line in text.splitlines() if line.startswith('COMPACT SHADER BANK PASS')))
        assert result['materialPairs'] == '10' and result['cases'] == '24'
        assert all(result[key] == '1' for key in ('vrABI', 'nativeBytecodeUnchanged', 'actualFinalPostPixels', 'noD3DWarnings'))
        assert bank['gpuCameraFrames'] == '12' and bank['warmCompilations'] == '0'
        if device == 'warp':
            assert result['materialCameraCompilations'] == '0' and bank['coldCompilations'] == '0'
        domain_runs.append(dict(coordinates=result, shaderBank=bank))
    tracked = [INPUT / 'src/AFWCompactWorkDomain.h', INPUT / 'tests/AFWCompactFeatureTests.cpp',
               INPUT / 'tests/AFWCompactFeatureFixture.h', ROOT / 'OpenCompositeSkyrimVR/tests/shaders/AFWGIHistory.hlsli',
               INPUT / 'src/AFWCompactShaderBank.h', INPUT / 'tests/AFWCompactDomainTests.cpp',
               INPUT / 'CMakeLists.txt', ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    files = []
    for path in tracked:
        dest = snapshots / path.name
        dest.write_bytes(path.read_bytes())
        files.append(dict(path=str(path.relative_to(ROOT)), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    assert installed_sources() == before_sources and baseline() == before_baseline
    report = dict(verified=True, deployed=False, runtimeReady=False, performanceSavingsMeasured=False,
                  featureRuns=feature_runs, existingDomainRuns=domain_runs,
                  installedShaderFilesUnchanged=len(before_sources), baseline=before_baseline,
                  sources=files, executableSHA256=dict(features=sha(feature_exe), domain=sha(domain_exe)),
                  manifestSHA256=sha(staged / 'shader-domain-manifest.json'),
                  cachedCameraVariants=len(list(cache.glob('*.afwshader'))),
                  limitations=['Representative feature permutations, not complete live shader coverage.',
                               'GPU filtering tests cover depth/radiance mip reduction and local shadow filtering; '
                               'core GI/SSR/diffusion compile and ABI checks are not visual qualification.',
                               'No live engine cached-state, allocation, feature dispatch/constant-buffer or temporal ownership integration.',
                               'Actual-view planning needs explicit resource provenance and shader coverage supplied by the live owner.',
                               'No OpenXR/runtime or headset timing run.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), featurePairs=21,
                         gpuDispatches=120, gpuRasterDraws=60, gpuCameraFrames=24,
                         installedShaderFilesUnchanged=len(before_sources), deployed=False, runtimeReady=False)))


if __name__ == '__main__':
    main()
