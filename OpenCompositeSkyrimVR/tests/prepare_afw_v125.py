"""Freeze the compact-domain foundation and evidence-only allocation plugin."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import pefile

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
INPUT = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
OUT = TESTS / 'artifacts/v125-single-eye-domain'
LOCAL = OUT / 'local-validation'


def read(p):
    return json.loads(p.read_text(encoding='utf-8-sig'))


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    assert not (OUT / 'deployment.json').exists(), 'Preserve deployed evidence'
    LOCAL.mkdir(parents=True, exist_ok=True)
    prior = read(TESTS / 'artifacts/v120-full-resolution-native/deployment.json')
    assert read(TESTS / 'artifacts/v124-lazy-post/restoration-latest.json')['verified']
    game = Path(prior['game'])
    assert not list(game.glob('*.request')), 'Another diagnostic is installed'
    for entry in prior['files']:
        assert sha(Path(entry['path'])) == entry['expected'], entry['path']
    static = read(OUT / 'domain-audit.json')
    assert static['complete'] and len(static['anchors']) == 34
    workers = static['allocatorWorkers']
    assert workers['colorPrefix'] == '488bc448895820555657488bec4881ec80000000'
    assert workers['depthPrefix'] == '48895c2410488974241848897c2420'
    shader = read(OUT / 'compact-shaders/shader-domain-manifest.json')
    assert shader['staged'] and not shader['liveReady'] and not shader['deployed']
    assert len(shader['nativeFiles']) == 150
    for item in shader['nativeFiles']:
        assert sha(game / 'Data/Shaders' / item['path']) == item['sha256'], item['path']
        assert sha(OUT / 'compact-shaders/native' / item['path']) == item['sha256']
    for device in ('hardware', 'warp'):
        for label, executable, args, required in (
            ('compact', 'OCUAFWCompactDomainTests', [str(OUT / 'compact-shaders'), device],
             ['COMPACT DOMAIN PASS', 'shaderCompilations=29', 'vrABI=1', 'nativeBytecodeUnchanged=1', 'actualFinalPostPixels=1', 'noD3DWarnings=1', 'liveReady=0']),
            ('allocator', 'OCUAFWTargetAllocationAuditTests', [device],
             ['TARGET ALLOCATION PASS', 'originalArgumentsExact=1', 'originalOnce=1', 'opaqueVRTails=1', 'actualDescriptors=1', 'x64Trampoline=1', 'noD3DWarnings=1', 'allocationMutation=0']),
        ):
            exe = INPUT / 'build/vs/Release' / (executable + '.exe')
            p = subprocess.run([str(exe), *args], capture_output=True, text=True)
            text = p.stdout + p.stderr
            (LOCAL / f'{label}-{device}.txt').write_text(text, encoding='utf-8')
            assert p.returncode == 0 and all(x in text for x in required), text
    p = subprocess.run(['python', '-m', 'unittest', 'discover', '-s', str(TESTS), '-p', 'test_afw_target_domain_report.py', '-v'], capture_output=True, text=True)
    (LOCAL / 'target-report-tests.txt').write_text(p.stdout + p.stderr, encoding='utf-8')
    assert p.returncode == 0 and 'Ran 9 tests' in p.stderr
    plugin = INPUT / 'build/vs/Release/AFWTargetDomainAudit.dll'
    with pefile.PE(str(plugin)) as pe:
        exports = {x.name.decode() for x in pe.DIRECTORY_ENTRY_EXPORT.symbols if x.name}
        assert 'SKSEPlugin_Load' in exports and 'SKSEPlugin_Query' in exports, exports
        imports = [x.dll.decode() for x in pe.DIRECTORY_ENTRY_IMPORT]
    shutil.copy2(plugin, OUT / plugin.name)
    # Native configured grid for this mapping run, with no DLSS or AFW. Neither
    # rendering implementation is replaced: exact baseline Input/backend stay.
    shutil.copy2(TESTS / 'artifacts/v120-full-resolution-native/opencomposite-test.ini', OUT / 'opencomposite-test.ini')
    shutil.copy2(game / 'opencomposite.ini', OUT / 'opencomposite-before.ini')
    assert sha(OUT / 'opencomposite-before.ini') == next(x['expected'] for x in prior['files'] if x['source'] == 'opencomposite-test.ini')
    paths = [TESTS / 'prepare_afw_compact_domain.py', TESTS / 'afw_single_eye_domain_audit.py',
             TESTS / 'afw_target_domain_report.py', TESTS / 'test_afw_target_domain_report.py',
             INPUT / 'src/AFWTargetAllocationAudit.h', INPUT / 'tests/AFWCompactDomainTests.cpp',
             INPUT / 'tests/AFWTargetAllocationAuditTests.cpp', INPUT / 'tests/AFWTargetDomainAuditPlugin.cpp',
             TESTS / 'prepare_afw_v125.py', TESTS / 'deploy_afw_v125.ps1', TESTS / 'restore_afw_after_v125.ps1',
             INPUT / 'CMakeLists.txt', plugin, OUT / plugin.name,
             OUT / 'opencomposite-test.ini', OUT / 'opencomposite-before.ini', OUT / 'domain-audit.json',
             OUT / 'compact-shaders/shader-domain-manifest.json',
             OUT / 'compact-shaders/overlay/Common/VR.hlsli',
             OUT / 'compact-shaders/overlay/Common/FrameBuffer.hlsli',
             OUT / 'compact-shaders/overlay/Common/AFWCompactDomain.hlsli']
    proof = dict(version='V125 domain foundation and read-only mapping', passed=True,
                 hardwareAndWARP=True, parserTests=9, gpuTests=True, staticInstructionAnchors=34,
                 nativeShaderFilesUnchanged=150, standaloneAuditPlugin=True, pluginExports=sorted(exports), pluginImports=imports,
                 runtimeCompactPipelineProven=False, compactShaderDeployment=False,
                 allocationMutation=False, performanceComparison=False, frameGPUReadback=False,
                 backendAndInputUnchanged=True, fullConfiguredNativeGrid=True,
                 files=[dict(path=p.relative_to(ROOT).as_posix(), sha256=sha(p)) for p in paths],
                 externalFiles=[dict(path=static['exe']['path'], sha256=static['exe']['sha256'])],
                 baselineFiles=prior['files'])
    (LOCAL / 'validation-manifest.json').write_text(json.dumps(proof, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(passed=True, standaloneAuditPlugin=True, allocationMutation=False, compactShaderDeployment=False)))


if __name__ == '__main__':
    main()
