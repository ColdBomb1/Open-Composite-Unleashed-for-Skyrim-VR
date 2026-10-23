"""Batch compact temporal ownership and prior domain checks, without deployment.

Uses a fresh frozen source tree. Does not launch Skyrim or access ShaderCache.
"""
from datetime import datetime
import json
from pathlib import Path
import sys

from verify_afw_compact_boundaries import baseline, installed_sources, sha, values, ROOT, INPUT, GAME
from verify_afw_compact_features import run


def main():
    before_sources, before_baseline = installed_sources(), baseline()
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v127-compact-temporal' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    staged = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', staged], out / 'staging.txt')
    manifest = json.loads((staged / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == before_sources and len(manifest['overlayFiles']) == 15
    assert not manifest['deployed'] and not manifest['liveReady']
    for entry in manifest['overlayFiles']:
        assert sha(staged / 'overlay' / entry['path']) == entry['sha256']
    names = ('Temporal', 'Feature', 'Domain', 'Creation', 'Presentation')
    executables = {name: INPUT / f'build/vs/Release/OCUAFWCompact{name}Tests.exe' for name in names}
    cache = out / 'shader-cache'
    runs = []
    native_properties = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v125-single-eye-domain/offline-target-replay/native-instruction-properties.tsv'
    (out / 'native-instruction-properties.tsv').write_bytes(native_properties.read_bytes())
    for device in ('hardware', 'warp'):
        text = run([executables['Temporal'], staged, device], out / f'temporal-{device}.txt')
        temporal = values(next(line for line in text.splitlines() if line.startswith('COMPACT TEMPORAL PASS')))
        assert temporal['gpuDispatches'] == '290' and temporal['cameraFrames'] == '144'
        for key in ('nativeBytecodeUnchanged', 'ownedABI', 'sameEyeSequence2', 'cameraMotion', 'objectMotionRejected',
                    'noHistoryCopies', 'oddMipSizes', 'lifetimeReset', 'scopedBindingsRestore', 'cameraMotionDefault',
                    'bankCoupled', 'noD3DWarnings'):
            assert temporal[key] == '1'
        text = run([executables['Feature'], staged, device], out / f'features-{device}.txt')
        features = values(next(line for line in text.splitlines() if line.startswith('COMPACT FEATURES PASS')))
        assert features['featurePairs'] == '21' and features['gpuDispatches'] == '60' and features['gpuRasterDraws'] == '30'
        assert all(features[k] == '1' for k in ('nativeBytecodeUnchanged', 'resourcesABI', 'sourceEffectsRetained', 'absentPartnerRejected', 'noD3DWarnings'))
        text = run([executables['Domain'], staged, device, cache], out / f'materials-bank-{device}.txt')
        domain = values(next(line for line in text.splitlines() if line.startswith('COMPACT DOMAIN PASS')))
        bank = values(next(line for line in text.splitlines() if line.startswith('COMPACT SHADER BANK PASS')))
        assert domain['materialPairs'] == '10' and domain['cases'] == '24'
        assert all(domain[k] == '1' for k in ('vrABI', 'nativeBytecodeUnchanged', 'actualFinalPostPixels', 'noD3DWarnings'))
        assert bank['gpuCameraFrames'] == '12' and bank['warmCompilations'] == '0'
        if device == 'warp':
            assert domain['materialCameraCompilations'] == '0' and bank['coldCompilations'] == '0'
        text = run([executables['Creation'], device, out / 'native-instruction-properties.tsv',
                    out / f'creation-properties-{device}.tsv'], out / f'creation-contract-{device}.txt')
        creation = values(next(line for line in text.splitlines() if line.startswith('COMPACT CREATION PASS')))
        assert creation['noD3DWarnings'] == '1' and creation['identicalEyeGrid'] == '1'
        text = run([executables['Presentation'], device], out / f'presentation-contract-{device}.txt')
        presentation = values(next(line for line in text.splitlines() if line.startswith('COMPACT PRESENTATION PASS')))
        assert presentation['noD3DWarnings'] == '1'
        runs.append(dict(device=device, temporal=temporal, features=features, materials=domain, shaderBank=bank,
                         creation=creation, presentation=presentation))
    tracked = [INPUT / 'src/AFWCompactTemporal.h', INPUT / 'src/AFWCompactShaderBank.h',
               INPUT / 'tests/AFWCompactTemporalTests.cpp', INPUT / 'tests/AFWCompactFeatureFixture.h',
               INPUT / 'tests/AFWCompactFeatureTests.cpp', INPUT / 'src/AFWCompactWorkDomain.h',
               INPUT / 'CMakeLists.txt', ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
               ROOT / 'OpenCompositeSkyrimVR/tests/shaders/AFWGIHistory.hlsli', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    sources = []
    for path in tracked:
        destination = snapshots / path.name
        destination.write_bytes(path.read_bytes())
        sources.append(dict(path=str(path.relative_to(ROOT)), sha256=sha(path), snapshot=str(destination.relative_to(out))))
    assert installed_sources() == before_sources and baseline() == before_baseline
    report = dict(verified=True, deployed=False, runtimeReady=False, performanceSavingsMeasured=False,
                  runs=runs, installedShaderFilesUnchanged=len(before_sources), baseline=before_baseline,
                  sources=sources, executableSHA256={name: sha(exe) for name, exe in executables.items()},
                  manifestSHA256=sha(staged / 'shader-domain-manifest.json'),
                  nativeCreationPropertiesSHA256=sha(native_properties),
                  limitations=['GI temporal producer/bank/pass tested on synthetic plane scenes; not connected to live CS feature graph.',
                               'Same-eye static-world reprojection rejects current one-frame object-motion residual; it does not reconstruct two-frame animated object velocity.',
                               'Other temporal consumers (TAA, upscaling, reflection history, etc.) still require their own ownership/integration.',
                               'Full shader catalog, cached engine state, live feature sizing/producers, UI and finished-pair XR integration remain closed.',
                               'No headset visual qualification, live compact epoch or timing result.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), temporalGPUDispatches=580,
                         temporalCameraFrames=288, featureGPUDispatches=120, rasterDraws=60,
                         installedShaderFilesUnchanged=150, deployed=False, runtimeReady=False)))


if __name__ == '__main__':
    main()
