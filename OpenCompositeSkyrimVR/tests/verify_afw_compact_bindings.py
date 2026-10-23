"""Qualify post-flush raster binding and healthy CS allocation transitions."""
from datetime import datetime
import json
from pathlib import Path
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha, values
from verify_afw_compact_producer import CS, run


def main():
    before_sources, before_baseline = installed_sources(), baseline()
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v129-compact-bindings' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    staged = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', staged], out / 'stage.txt')
    manifest = json.loads((staged / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == before_sources and len(manifest['overlayFiles']) == 15
    exe = INPUT / 'build/vs/Release/OCUAFWCompactBindingsTests.exe'
    reports = []
    for device in ('hardware', 'warp'):
        text = run([exe, staged, device, out / f'cache-{device}'], out / f'bindings-{device}.txt')
        result = values(next(line for line in text.splitlines() if line.startswith('COMPACT BINDINGS PASS')))
        assert result['gpuDraws'] == '24' and result['frames'] == '12'
        assert result['rejectionCases'] == '7' and result['allocationEpochs'] == '2'
        assert result['warmCompilations'] == '0' and result['liveReady'] == '0'
        assert all(result[k] == '1' for k in ('cachedCameraObjects', 'independentNativePixels', 'fullCompactPixels',
                                             'depthOnly', 'catalogRaceRejected', 'noD3DWarnings'))
        reports.append(dict(device=device, bindings=result))
    dll = CS / 'build/ALL-VS2022/Release/CommunityShaders.dll'
    build_log = CS / 'build/afw-v129-build.log'
    build = build_log.read_text(encoding='utf-8-sig')
    assert 'error C' not in build and 'error LNK' not in build and 'CommunityShaders.vcxproj ->' in build
    dumpbin = Path('C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/dumpbin.exe')
    exports = run([dumpbin, '/exports', dll], out / 'cs-exports.txt')
    assert 'CommunityShadersAFWCompactV2' in exports and 'CommunityShadersAFWCompactV1' not in exports
    (out / 'CommunityShaders-compact-bindings.dll').write_bytes(dll.read_bytes())
    (out / 'cs-build.txt').write_bytes(build_log.read_bytes())
    tracked = [CS / 'src/Hooks.cpp', CS / 'src/AFW/CompactPipeline.h', CS / 'src/AFW/CompactPipeline.cpp',
               CS / 'src/AFW/CompactProducer.h', INPUT / 'src/AFWCompactProducerContract.h',
               INPUT / 'src/AFWCompactShaderBank.h', INPUT / 'src/AFWCompactWorkDomain.h',
               INPUT / 'tests/AFWCompactBindingsTests.cpp', INPUT / 'tests/AFWCompactFeatureFixture.h',
               INPUT / 'CMakeLists.txt', CS / 'CMakeLists.txt', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    sources = []
    for index, path in enumerate(tracked):
        dest = snapshots / f'{index:02}-{path.name}'
        dest.write_bytes(path.read_bytes())
        sources.append(dict(path=str(path), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    assert installed_sources() == before_sources and baseline() == before_baseline
    report = dict(verified=True, deployed=False, liveReady=False, performanceSavingsMeasured=False,
                  runs=reports, gpuDraws=48, frames=24, producerExecutableSHA256=sha(exe), csDLLSHA256=sha(dll),
                  sources=sources, baseline=before_baseline, installedShaderFilesUnchanged=150,
                  actualMaterialPostFlushHookConnected=True, allocationAPI='V2, healthy generation transition only',
                  limitations=['Material engine state flush is connected; direct feature/utility draws still need coverage.',
                               'This queries D3D state at a material flush; live CPU cost has not been measured.',
                               'Input preparation/creation/frame coupling and complete live shader catalog remain unconnected.',
                               'Camera/viewport/instance producers, GI history, independent UI and live XR pair remain closed.',
                               'No live compact epoch, headset or timing qualification.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), gpuDraws=48, frames=24,
                         actualCSBuild=True, deployed=False, liveReady=False)))


if __name__ == '__main__':
    main()
