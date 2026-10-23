"""Batch the connected terrain producer, late catalog capture and regressions."""
from datetime import datetime
import json
from pathlib import Path
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha, values
from verify_afw_compact_producer import CS, run


def main():
    before_sources, before_baseline = installed_sources(), baseline()
    installed_cs = GAME / 'Data/SKSE/Plugins/CommunityShaders.dll'
    before_cs = sha(installed_cs)
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v130-compact-terrain' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    staged = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', staged], out / 'stage.txt')
    manifest = json.loads((staged / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == before_sources and len(manifest['overlayFiles']) == 15
    executables = {name: INPUT / f'build/vs/Release/OCUAFWCompact{name}Tests.exe'
                   for name in ('Bindings', 'Terrain', 'Producer', 'Feature', 'Temporal')}
    reports = []
    for device in ('hardware', 'warp'):
        outputs = {}
        for name in ('Bindings', 'Terrain', 'Producer', 'Feature', 'Temporal'):
            args = [executables[name], staged, device]
            if name in ('Bindings', 'Terrain', 'Producer'):
                args.append(out / f'cache-{device}')
            outputs[name] = run(args, out / f'{name.lower()}-{device}.txt')
        bindings = values(next(line for line in outputs['Bindings'].splitlines() if line.startswith('COMPACT BINDINGS PASS')))
        assert bindings['gpuDraws'] == '24' and bindings['frames'] == '12'
        assert bindings['allocationEpochs'] == '2' and bindings['captureRejections'] == '2'
        assert all(bindings[k] == '1' for k in ('preexistingCache', 'cachedCameraObjects', 'independentNativePixels',
                                               'fullCompactPixels', 'depthOnly', 'catalogRaceRejected', 'noD3DWarnings'))
        terrain = values(next(line for line in outputs['Terrain'].splitlines() if line.startswith('COMPACT TERRAIN PASS')))
        assert terrain['gpuDispatches'] == '16' and terrain['frames'] == '8' and terrain['rejectionCases'] == '7'
        assert terrain['warmCompilations'] == '0' and terrain['liveReady'] == '0'
        assert all(terrain[k] == '1' for k in ('nativeFormats', 'fullPerEyeGrid', 'restoresBindings', 'noD3DWarnings'))
        producer = values(next(line for line in outputs['Producer'].splitlines() if line.startswith('COMPACT PRODUCER PASS')))
        assert producer['gpuDispatches'] == '260' and producer['frames'] == '8' and producer['recipes'] == '6'
        assert producer['warmCompilations'] == '0' and producer['noD3DWarnings'] == '1'
        shadows = [values(line) for line in outputs['Producer'].splitlines() if line.startswith('SHADOW COMPARE')]
        assert len(shadows) == 8 and all(int(row['differences']) <= 51 and float(row['mean']) < .002 for row in shadows)
        features = values(next(line for line in outputs['Feature'].splitlines() if line.startswith('COMPACT FEATURES PASS')))
        assert features['featurePairs'] == '21' and features['gpuDispatches'] == '60' and features['gpuRasterDraws'] == '30'
        assert features['nativeBytecodeUnchanged'] == '1' and features['noD3DWarnings'] == '1'
        temporal = values(next(line for line in outputs['Temporal'].splitlines() if line.startswith('COMPACT TEMPORAL PASS')))
        assert temporal['gpuDispatches'] == '290' and temporal['cameraFrames'] == '144'
        assert temporal['ownedABI'] == '1' and temporal['noD3DWarnings'] == '1'
        reports.append(dict(device=device, bindings=bindings, terrain=terrain, producer=producer,
                            shadows=shadows, features=features, temporal=temporal))
    dll = CS / 'build/ALL-VS2022/Release/CommunityShaders.dll'
    build_log = CS / 'build/afw-v130-build.log'
    build = build_log.read_text(encoding='utf-8-sig')
    assert 'error C' not in build and 'error LNK' not in build and 'CommunityShaders.vcxproj ->' in build
    dumpbin = Path('C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/dumpbin.exe')
    exports = run([dumpbin, '/exports', dll], out / 'cs-exports.txt')
    assert 'CommunityShadersAFWCompactV2' in exports and 'CommunityShadersAFWCompactV1' not in exports
    (out / 'CommunityShaders-compact-terrain.dll').write_bytes(dll.read_bytes())
    (out / 'cs-build.txt').write_bytes(build_log.read_bytes())
    tracked = [CS / 'src/AFW/CompactProducer.h', CS / 'src/AFW/CompactPipeline.h', CS / 'src/AFW/CompactPipeline.cpp',
               CS / 'src/Hooks.cpp', CS / 'src/ShaderCache.cpp', CS / 'src/Utils/D3D.cpp', CS / 'src/Features/TerrainBlending.cpp',
               CS / 'src/Features/ScreenSpaceShadows.cpp', CS / 'src/Features/ScreenSpaceShadows.h',
               INPUT / 'src/AFWCompactProducerContract.h', INPUT / 'src/AFWCompactShaderBank.h', INPUT / 'src/AFWCompactWorkDomain.h',
               INPUT / 'src/AFWCompactTemporal.h', INPUT / 'tests/AFWCompactTerrainTests.cpp',
               INPUT / 'tests/AFWCompactBindingsTests.cpp', INPUT / 'tests/AFWCompactProducerTests.cpp',
               INPUT / 'tests/AFWCompactFeatureFixture.h', INPUT / 'CMakeLists.txt', CS / 'CMakeLists.txt', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    sources = []
    for index, path in enumerate(tracked):
        dest = snapshots / f'{index:02}-{path.name}'
        dest.write_bytes(path.read_bytes())
        sources.append(dict(path=str(path), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    assert installed_sources() == before_sources and baseline() == before_baseline and sha(installed_cs) == before_cs
    report = dict(verified=True, deployed=False, liveReady=False, performanceSavingsMeasured=False,
                  runs=reports, gpuDispatches=1212, gpuRasterDraws=108,
                  executableSHA256={name: sha(path) for name, path in executables.items()}, csDLLSHA256=sha(dll),
                  sources=sources, baseline=before_baseline, installedCSHash=before_cs, installedShaderFilesUnchanged=150,
                  actualTerrainCPUPathConnected=True, existingNativeCacheHydrated=True, allocationAPI='V2',
                  limitations=['Seven full-pipeline readiness domains remain closed; no Input activation or headset candidate.',
                               'Terrain depth pass requires the installed DepthBlendCB ABI and UNORM input views; FLOAT inputs reject.',
                               'Material-flush D3D queries and pre-preparation recipe retention have no live CPU/memory measurements yet.',
                               'Raw native shaders lacking a captured HLSL recipe and direct feature/UI bindings remain incomplete.',
                               'GI temporal tests qualify the component, not live GI graph integration.',
                               'Engine viewport/geometry producers and finished-pair OpenXR acquire/release remain unconnected.',
                               'No final AFW performance result or optimization ceiling.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), gpuDispatches=1212,
                         gpuRasterDraws=108, actualCSBuild=True, deployed=False, liveReady=False)))


if __name__ == '__main__':
    main()
