"""Verify actual CS producer code and native-sized contact shadows, no deployment."""
from datetime import datetime
import json
from pathlib import Path
import subprocess
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha, values

CS = Path('C:/Users/JLWel/Documents/GitHub/cs-pl-vr')


def run(command, log, timeout=120):
    result = subprocess.run([str(arg) for arg in command], capture_output=True, text=True, timeout=timeout)
    log.write_text(result.stdout + result.stderr, encoding='utf-8')
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def main():
    original_sources, original_baseline = installed_sources(), baseline()
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v128-compact-producer' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    staged = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', staged], out / 'stage.txt')
    manifest = json.loads((staged / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == original_sources and len(manifest['overlayFiles']) == 15
    executable = INPUT / 'build/vs/Release/OCUAFWCompactProducerTests.exe'
    reports = []
    for device in ('hardware', 'warp'):
        text = run([executable, staged, device, out / f'cache-{device}'], out / f'producer-{device}.txt')
        result = values(next(line for line in text.splitlines() if line.startswith('COMPACT PRODUCER PASS')))
        assert result['frames'] == '8' and result['recipes'] == '6' and result['rejectionCases'] == '7'
        assert result['gpuDispatches'] == '260' and result['warmCompilations'] == '0'
        assert result['fullPerEyeGrid'] == '1' and result['noD3DWarnings'] == '1'
        comparisons = [values(line) for line in text.splitlines() if line.startswith('SHADOW COMPARE')]
        assert len(comparisons) == 8
        assert all(int(row['differences']) <= 51 and float(row['mean']) < .002 for row in comparisons)
        reports.append(dict(producer=result, shadows=comparisons))
    dll = CS / 'build/ALL-VS2022/Release/CommunityShaders.dll'
    build_log = CS / 'build/afw-v128-build-final.log'
    build = build_log.read_text(encoding='utf-8-sig')
    assert 'error C' not in build and 'error LNK' not in build and 'CommunityShaders.vcxproj ->' in build
    dumpbin = Path('C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/dumpbin.exe')
    exports = run([dumpbin, '/exports', dll], out / 'cs-exports.txt')
    assert 'CommunityShadersAFWCompactV1' in exports
    # Keep a single candidate DLL receipt so a later native-only build cannot
    # silently replace the binary this verification qualified. No PDB/cache copy.
    (out / 'CommunityShaders-compact-producer.dll').write_bytes(dll.read_bytes())
    (out / 'cs-build.txt').write_bytes(build_log.read_bytes())
    tracked = [CS / 'src/AFW/CompactPipeline.h', CS / 'src/AFW/CompactPipeline.cpp', CS / 'src/AFW/CompactProducer.h',
               CS / 'src/ShaderCache.cpp', CS / 'src/Utils/D3D.cpp', CS / 'src/Features/ScreenSpaceShadows.cpp',
               CS / 'src/Features/ScreenSpaceShadows.h', CS / 'src/Features/ScreenSpaceShadows/bend_sss_cpu.h',
               CS / 'CMakeLists.txt', INPUT / 'src/AFWCompactProducerContract.h', INPUT / 'src/AFWCompactShaderBank.h',
               INPUT / 'src/AFWCompactWorkDomain.h', INPUT / 'tests/AFWCompactProducerTests.cpp', INPUT / 'CMakeLists.txt',
               ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    files = []
    for index, path in enumerate(tracked):
        dest = snapshots / f'{index:02}-{path.name}'
        dest.write_bytes(path.read_bytes())
        files.append(dict(path=str(path), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    assert installed_sources() == original_sources and baseline() == original_baseline
    report = dict(verified=True, deployed=False, liveReady=False, performanceSavingsMeasured=False,
                  actualCSCompilerPathsConnected=['ShaderCache VS/PS/CS successful object creation', 'Util feature/utility compilation'],
                  actualCSShadowProducerConnected=True, shaderRecipes=6, gpuDispatches=520, alternatingFrames=16,
                  runs=reports, sources=files, producerExecutableSHA256=sha(executable), csDLLSHA256=sha(dll),
                  csBuild='ALL-VS2022 Release, compact support ON, no auto-deployment or packaging',
                  baseline=original_baseline, installedShaderFilesUnchanged=150,
                  nativeShadowComparison='same odd per-eye grid and depth formats; native repeat envelope and one-pixel boundary tolerance, not bit-exact',
                  limitations=['Input does not call the new CS preparation/allocation/frame interface yet.',
                               'Full native/replacement shader catalog and graphics shader bind routing remain incomplete.',
                               'CS GI temporal and other feature CPU producers are not connected; unlisted owned ABI rejects.',
                               'Engine camera/viewport/geometry count, independent targets/UI and XR pair routing remain closed.',
                               'No headset or live performance qualification.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), gpuDispatches=520,
                         frames=16, actualCSBuild=True, deployed=False, liveReady=False)))


if __name__ == '__main__':
    main()
