"""Verify actual compute routing order and production producer on both devices.

No game process, installation, activation or live performance qualification.
"""
from datetime import datetime
import json
from pathlib import Path
import sys

from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha, values
from verify_afw_compact_producer import CS, run


def engine_order(out):
    import capstone
    from afw_single_eye_domain_audit import CODE_SHA, EXE_SHA
    code_path = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v117-post-chain/engine-static/code-1000.bin'
    assert sha(code_path) == CODE_SHA and sha(GAME / 'SkyrimVR.exe') == EXE_SHA
    address_library = GAME / 'Data/SKSE/Plugins/version-1-4-15-0.csv'
    assert '75532,0dc1250' in address_library.read_text() and '75580,0dc2e70' in address_library.read_text()
    code = code_path.read_bytes()
    anchors = [(0xdc126a, 'call', '0xdc2e70'),
               (0xdc1279, 'mov', 'rdx, qword ptr [rbx + 0x60]'),
               (0xdc1283, 'call', 'qword ptr [rax + 0x228]'),
               (0xdc12a0, 'call', 'qword ptr [rax + 0x238]'),
               (0xdc12c9, 'jmp', 'qword ptr [rax + 0x148]')]
    decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    receipts = []
    for rva, mnemonic, operands in anchors:
        instruction = next(decoder.disasm_lite(code[rva - 0x1000:rva - 0x1000 + 16], rva))
        assert instruction[2:] == (mnemonic, operands), hex(rva)
        receipts.append(dict(rva=hex(rva), instruction=f'{mnemonic} {operands}',
                             bytes=code[rva - 0x1000:rva - 0x1000 + instruction[1]].hex()))
    (out / 'native-compute-dispatch.txt').write_text('\n'.join(
        f'{rva:x}: {mnemonic} {operands}' for rva, _, mnemonic, operands in
        decoder.disasm_lite(code[0xdc1255 - 0x1000:0xdc12d0 - 0x1000], 0xdc1255)) + '\n')
    return dict(codeSHA256=CODE_SHA, exeSHA256=EXE_SHA, addressLibrarySHA256=sha(address_library),
                flushReturnRVA='0xdc126f', anchors=receipts,
                scope='Reviewed archived VR body; live hook ordering still requires runtime qualification.')


def main():
    before_sources, before_baseline = installed_sources(), baseline()
    installed_cs = GAME / 'Data/SKSE/Plugins/CommunityShaders.dll'
    before_cs = sha(installed_cs)
    out = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v131-compact-compute' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    out.mkdir(parents=True)
    order = engine_order(out)
    staged = out / 'staged'
    run([sys.executable, ROOT / 'OpenCompositeSkyrimVR/tests/prepare_afw_compact_domain.py',
         '--shaders', GAME / 'Data/Shaders', '--output', staged], out / 'stage.txt')
    manifest = json.loads((staged / 'shader-domain-manifest.json').read_text())
    assert manifest['nativeFiles'] == before_sources and len(manifest['overlayFiles']) == 15
    reports = []
    executables = {name: INPUT / f'build/vs/Release/OCUAFWCompact{name}Tests.exe'
                   for name in ('Terrain', 'Bindings', 'Producer')}
    for device in ('hardware', 'warp'):
        outputs = {name: run([exe, staged, device, out / f'cache-{device}'], out / f'{name.lower()}-{device}.txt')
                   for name, exe in executables.items()}
        engine = values(next(line for line in outputs['Terrain'].splitlines() if line.startswith('COMPACT ENGINE COMPUTE PASS')))
        assert engine['gpuDispatches'] == '8' and engine['frames'] == '5' and engine['rejectionCases'] == '7'
        assert engine['frameCompilations'] == '0' and engine['liveReady'] == '0'
        assert all(engine[key] == '1' for key in ('actualUAVDomain', 'lateBind', 'independentNative', 'cachedObjects'))
        terrain = values(next(line for line in outputs['Terrain'].splitlines() if line.startswith('COMPACT TERRAIN PASS')))
        assert terrain['gpuDispatches'] == '16' and terrain['noD3DWarnings'] == '1' and terrain['warmCompilations'] == '0'
        bindings = values(next(line for line in outputs['Bindings'].splitlines() if line.startswith('COMPACT BINDINGS PASS')))
        assert bindings['gpuDraws'] == '24' and bindings['allocationEpochs'] == '2' and bindings['captureRejections'] == '2'
        assert bindings['warmCompilations'] == '0' and bindings['noD3DWarnings'] == '1'
        producer = values(next(line for line in outputs['Producer'].splitlines() if line.startswith('COMPACT PRODUCER PASS')))
        assert producer['gpuDispatches'] == '260' and producer['warmCompilations'] == '0' and producer['noD3DWarnings'] == '1'
        reports.append(dict(device=device, engineCompute=engine, terrain=terrain, rasterBindings=bindings, shadows=producer))
    dll = CS / 'build/ALL-VS2022/Release/CommunityShaders.dll'
    build_log = CS / 'build/afw-v131-build.log'
    build = build_log.read_text(encoding='utf-8-sig')
    assert 'error C' not in build and 'error LNK' not in build and 'CommunityShaders.vcxproj ->' in build
    (out / 'CommunityShaders-compact-compute.dll').write_bytes(dll.read_bytes())
    (out / 'cs-build.txt').write_bytes(build_log.read_bytes())
    tracked = [CS / 'src/AFW/CompactProducer.h', CS / 'src/AFW/CompactPipeline.h', CS / 'src/AFW/CompactPipeline.cpp',
               CS / 'src/Hooks.cpp', CS / 'src/ShaderCache.cpp', CS / 'src/Utils/D3D.cpp', CS / 'src/Features/TerrainBlending.cpp',
               INPUT / 'src/AFWCompactProducerContract.h', INPUT / 'src/AFWCompactShaderBank.h', INPUT / 'src/AFWCompactWorkDomain.h',
               INPUT / 'tests/AFWCompactTerrainTests.cpp', INPUT / 'tests/AFWCompactBindingsTests.cpp',
               INPUT / 'tests/AFWCompactProducerTests.cpp', INPUT / 'tests/AFWCompactFeatureFixture.h',
               INPUT / 'CMakeLists.txt', CS / 'CMakeLists.txt', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    sources = []
    for index, path in enumerate(tracked):
        dest = snapshots / f'{index:02}-{path.name}'
        dest.write_bytes(path.read_bytes())
        sources.append(dict(path=str(path), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    assert installed_sources() == before_sources and baseline() == before_baseline and sha(installed_cs) == before_cs
    report = dict(verified=True, deployed=False, liveReady=False, performanceSavingsMeasured=False,
                  runs=reports, gpuDispatches=568, gpuRasterDraws=48, nativeEngineComputeOrder=order,
                  executableSHA256={name: sha(path) for name, path in executables.items()}, csDLLSHA256=sha(dll),
                  sources=sources, baseline=before_baseline, installedCSHash=before_cs, installedShaderFilesUnchanged=150,
                  actualComputePostFlushRouteConnected=True, allocationAPI='V2',
                  limitations=['Engine compute shader routing only; dispatch dimensions are unchanged and not qualified by this route.',
                               'Compact compute outputs require tagged 2D UAVs. Volume, buffer and array output domains remain unqualified.',
                               'The fixture supplies correct depth-merge constants/counts; it does not exercise a live engine dispatch.',
                               'Complete post-processing catalog, GI graph/history, camera/viewport/geometry and per-eye UI/XR remain incomplete.',
                               'All seven whole-pipeline readiness gates remain closed; Input does not activate a compact epoch.',
                               'No headset or live performance qualification; no final AFW savings or ceiling claim.'])
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), gpuDispatches=568,
                         gpuRasterDraws=48, actualCSBuild=True, deployed=False, liveReady=False)))


if __name__ == '__main__':
    main()
