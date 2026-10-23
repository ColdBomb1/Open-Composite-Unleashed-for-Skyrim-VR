"""Freeze V118 binaries, checked sources and local proof without starting VR."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
OLD = TESTS / 'artifacts/v115-finished-presentation'
OUT = TESTS / 'artifacts/v118-scene-transitions'
LOCAL = OUT / 'local-validation'
INPUT = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    assert not (OUT / 'deployment.json').exists(), 'Do not replace a deployed receipt'
    accepted = read(OLD / 'run-20261001-042034/run-result.json')
    assert accepted['result'] == 'COMPLETE' and accepted['displayedQualityPassed'] and accepted['menuResetVerified']
    assert read(OLD / 'restoration-latest.json')['verified']
    failed_run = read(TESTS / 'artifacts/v117-post-chain/run-20261001-063428/run-result.json')
    assert failed_run['result'] == 'STOPPED' and failed_run['userFollowedRequestedSequence']
    assert read(TESTS / 'artifacts/v117-post-chain/restoration-latest.json')['verified']
    previous = read(OLD / 'deployment.json')
    for f in previous['files']:
        assert sha(Path(f['path'])) == f['expected'], 'Accepted baseline changed: ' + f['path']
    game = Path(previous['game'])
    assert not list(game.glob('*.request')), 'Another diagnostic request is active'
    for target in ('input', 'backend'):
        build = (LOCAL / f'{target}-build-final.txt').read_text(encoding='utf-8-sig')
        assert 'error C' not in build and 'error LNK' not in build
        assert ('OpenCompositeInput.dll' if target == 'input' else 'vrclient_x64.dll') in build
    for device in ('hardware', 'warp'):
        pipeline = (LOCAL / f'pipeline-{device}-final.txt').read_text(encoding='utf-8-sig')
        for flag in ('noD3DWarnings=1', 'bothSourceEyeOrders=1', 'encodedXRCropExact=1',
                     'guardPixelsUnchanged=1', 'presentationResetReprime=1', 'completedPartnerBeforeBothSubmits=1',
                     'UI OWNERSHIP PASS', 'COMPARE SCHEDULE PASS', 'FRAME TIMING PASS', 'SCENE TRANSITION PASS'):
            assert flag in pipeline, (device, flag)
        post = (LOCAL / f'post-{device}-final.txt').read_text(encoding='utf-8-sig')
        assert 'FINAL POST PASS' in post and 'nonunitSelectedPixels=777888' in post and 'originalFinalBytecode=1' in post
    assert 'OK' in (LOCAL / 'report-tests.txt').read_text(encoding='utf-8-sig')
    # Pixel/dispatch/depth algorithms are unchanged; the enclosing controller is
    # deliberately excluded because its timing and final-color hook are new.
    reused = read(OLD / 'local-validation/reused-proof.json')
    # V118 adds read-only geometry state accessors; all GPU routing bytes match.
    geometry = INPUT / 'src/AFWFinishedEyeGeometry.h'
    accessors = b'    bool Armed(ID3D11DeviceContext* context)const noexcept{return owner_==GetCurrentThreadId()&&armed_&&context==context_;}\r\n    bool Failed()const noexcept{return failure_[0]!=0;}\r\n'
    original = next(f for f in reused['files'] if Path(f['path']).name == geometry.name)
    assert geometry.read_bytes().count(accessors) == 1
    assert hashlib.sha256(geometry.read_bytes().replace(accessors,b'')).hexdigest() == original['sha256']
    original.update(sha256=sha(geometry), onlyChange='read-only armed/failure accessors; normalized GPU routing equals V115')
    reused['files'] = [f for f in reused['files'] if Path(f['path']).name != 'AFWEngineEye.h']
    for item in reused['files']:
        assert sha(ROOT / item['path']) == item['sha256'], item['path']
    for item in reused['evidence']:
        assert sha(ROOT / item['evidence']) == item['sha256'], item['evidence']
    reused.update(reuseScope='Unchanged world/player shader, dispatch, depth and binding algorithms only. Controller, partial boundary ownership, final-color output and timing tested freshly.',
                  controllerUnchanged=False, freshPipelineTests=True)
    write(LOCAL / 'reused-proof.json', reused)
    # Read-only audit of this executable's decrypted live code established the
    # final-color effect boundary and original dynamic sampling-map producer.
    code = (TESTS / 'artifacts/v117-post-chain/engine-static/code-1000.bin').read_bytes()
    assert hashlib.sha256(code).hexdigest() == 'ca55f0584fa8a33ea95718359136b89170a83000a759fe2b07afaa2b00c3f361'
    prefix = bytes.fromhex('48 89 5c 24 18 48 89 74 24 20 55 48 8d 6c 24 a9')
    assert code[0x132c530-0x1000:0x132c530-0x1000+len(prefix)] == prefix
    assert sha(game / 'SkyrimVR.exe') == '6961efb4f4775a307b0fc9a3d637542c1e090be207d3b09467eab216b7f87971'
    write(LOCAL / 'native-entry-audit.json', dict(passed=True, rva='0x132c530', prefix=prefix.hex(),
          executableSha256=sha(game / 'SkyrimVR.exe'), loadedCodeSha256=hashlib.sha256(code).hexdigest(),
          effect='ISFullScreenVR', originalSamplingMapRetained=True, toneMapFull=True))
    shaders = read(OLD / 'installed-shader-integrity-before.json')
    assert shaders['shadersCompared'] == 150
    for f in shaders['files']:
        assert sha(Path(f['path'])) == f['sha256'], f['path']
    write(OUT / 'installed-shader-integrity-before.json', shaders)
    backend = ROOT / 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
    runner = INPUT / 'build/vs/Release/OCUAFWBindingReadinessSmoke.exe'
    results = []
    for old_case in sorted((OLD / 'local-validation/configs').iterdir()):
        case = LOCAL / 'configs' / old_case.name
        case.mkdir(parents=True, exist_ok=True)
        for name in ('opencomposite.ini', 'receipt.json'):
            shutil.copy2(old_case / name, case / name)
        expected = read(old_case / 'proof-final/result.json')['bindings'][0]['expectedReady']
        proof = case / 'proof-final'
        if not proof.exists():
            cmd = [sys.executable, str(TESTS / 'smoke_afw_config.py'), str(backend),
                   str(case / 'opencomposite.ini'), str(case / 'receipt.json'), str(proof),
                   '--dependency-directory', str(game), '--binding-runner', str(runner),
                   '--binding-ready', str(int(expected))]
            with (case / 'smoke-output-final.txt').open('w', encoding='utf-8') as stream:
                completed = subprocess.run(cmd, stdout=stream, stderr=subprocess.STDOUT)
            assert completed.returncode == 0, old_case.name
        r = read(proof / 'result.json')
        assert r['passed'] and r['dllSha256'] == sha(backend) and len(r['bindings']) == 2 and all(b['passed'] for b in r['bindings'])
        results.append(r)
        print('Production configuration/export PASS:', old_case.name, flush=True)
    write(LOCAL / 'binding-export-summary.json', dict(passed=True, configurations=6, deviceChecks=12, results=results))
    frozen = OUT / 'checkpoint'
    frozen.mkdir(exist_ok=True)
    source_paths = [
        INPUT / 'src/Main.cpp', INPUT / 'src/AFWEngineEye.h', INPUT / 'src/AFWFinishedEyePost.h',
        INPUT / 'src/AFWLateColorIdentity.h', INPUT / 'src/AFWFinishedEyeScene.h',
        INPUT / 'src/AFWFinishedEyeGeometry.h', INPUT / 'src/AFWFinishedEyePipelineState.h',
        INPUT / 'tests/AFWFinishedEyePipelineTests.cpp',
        INPUT / 'tests/AFWFinishedFrameTimingTests.cpp', INPUT / 'tests/AFWUILayerOwnershipTests.cpp',
        ROOT / 'OpenCompositeSkyrimVR/tests/AFWLateColorStencilTests.cpp',
        *[ROOT / f'OpenCompositeSkyrimVR/OpenOVR/Compositor/{name}' for name in
          ('dx11compositor.cpp', 'AFWUILayer.h', 'AFWFinishedEyeTiming.h', 'AFWFinishedEyeCompare.h', 'AFWFinishedEyePresentation.h')],
        TESTS / 'prepare_afw_v118.py', TESTS / 'deploy_afw_v118.ps1', TESTS / 'restore_afw_after_v118.ps1',
        TESTS / 'afw_finished_compare_report.py', TESTS / 'test_afw_finished_compare_report.py']
    for src in source_paths:
        dst = frozen / src.relative_to(ROOT)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
    shutil.copy2(backend, OUT / 'openvr_api.dll')
    shutil.copy2(INPUT / 'build/vs/Release/OpenCompositeInput.dll', OUT / 'OpenCompositeInput.dll')
    shutil.copy2(OLD / 'opencomposite-test.ini', OUT / 'opencomposite-test.ini')
    paths = [*source_paths, backend, INPUT / 'build/vs/Release/OpenCompositeInput.dll', runner,
             OUT / 'openvr_api.dll', OUT / 'OpenCompositeInput.dll', OUT / 'opencomposite-test.ini',
             *LOCAL.glob('*-final.txt'), LOCAL / 'report-tests.txt', LOCAL / 'binding-export-summary.json',
             LOCAL / 'reused-proof.json', LOCAL / 'native-entry-audit.json', LOCAL / 'final-shader-proof-reuse.json',
             TESTS / 'artifacts/v117-post-chain/run-20261001-063428/run-result.json',
             OUT / 'installed-shader-integrity-before.json', *frozen.rglob('*')]
    paths = sorted(set(p for p in paths if p.is_file()))
    write(LOCAL / 'final-validation-manifest.json', dict(version='V118', passed=True,
          productionBuildsCurrent=True, hardwareAndWARP=True, partialBoundaryOwnership=True, nativeObservationWithoutReduction=True, guardedSceneWithdrawal=True,
          originalFinalShaderSelected=True, nonunitSamplingExact=True, toneMapFull=True,
          asynchronousQueries=True, completePairABBA=True, noPartnerPostProcessing=True,
          ordinaryNativeComparison=False, appGPUBusyTime=False,
          files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in paths]))
    print('V118 local proof frozen; backend:', sha(backend))


if __name__ == '__main__':
    main()
