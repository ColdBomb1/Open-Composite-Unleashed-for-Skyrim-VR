"""Freeze V122 rendering plus a bounded, excluded remaining-post-chain audit."""
import hashlib
import json
from pathlib import Path
import shutil
import pefile
from prepare_afw_v119 import smoke

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
INPUT = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
OUT = TESTS / 'artifacts/v123-post-budget'
LOCAL = OUT / 'local-validation'
NATIVE = TESTS / 'artifacts/v120-full-resolution-native'
PREVIOUS = TESTS / 'artifacts/v122-render-only'


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def main():
    assert not (OUT / 'deployment.json').exists(), 'Preserve deployed evidence'
    prior = read(NATIVE / 'deployment.json')
    game = Path(prior['game'])
    assert read(PREVIOUS / 'restoration-latest.json')['verified']
    assert not list(game.glob('*.request')), 'Another diagnostic is installed'
    for entry in prior['files']:
        assert sha(Path(entry['path'])) == entry['expected'], entry['path']
    shader_proof = read(NATIVE / 'installed-shader-integrity-before.json')
    assert shader_proof['shadersCompared'] == 150
    for entry in shader_proof['files']:
        assert sha(Path(entry['path'])) == entry['sha256'], entry['path']
    write(OUT / 'installed-shader-integrity-before.json', shader_proof)

    for device in ('hardware', 'warp'):
        checks = (
            ('post', ('POST AUDIT PASS', 'pixelExact=1', 'stateExact=1',
                      'nestedExclusiveCosts=1', 'unreadRingPreserved=1',
                      'malformedRejected=1', 'overflowRejected=1', 'noD3DWarnings=1')),
            ('DrawDetail', ('PASS draw detail', f'hardware={int(device == "hardware")}', 'debug=1')),
            ('TransferObserver', ('PASS transfer observers', f'device={device}')),
            ('RenderOnly', ('RENDER SCHEDULE PASS', 'DEPTH RECEIPT PASS',
                            'PARTNER OUTPUT PASS', 'RENDER PLAYER PASS', 'noD3DWarnings=1')),
            ('FinishedEyeDepth', ('FINISHED DEPTH PASS', 'sourceDepthExact=1',
                                 'sourceMRTExact=1', 'noD3DWarnings=1')),
            ('FinishedEyePipeline', ('PIPELINE PASS', 'SCENE TRANSITION PASS',
                                    'FRAME TIMING PASS', 'noD3DWarnings=1')),
        )
        for name, flags in checks:
            content = (LOCAL / f'{name}-{device}.txt').read_text(encoding='utf-8-sig')
            for flag in flags:
                assert flag in content, (name, device, flag)
        assert f'device={device}' in (LOCAL / f'post-{device}.txt').read_text(encoding='utf-8-sig')
    for name, count in (('render-report-tests.txt', 6), ('post-report-tests.txt', 9),
                        ('post-inventory-tests.txt', 16)):
        content = (LOCAL / name).read_text(encoding='utf-8-sig')
        assert f'Ran {count} tests' in content and '\nOK' in content, name
    assert read(LOCAL / 'prior-report-proof.json')['v122ReproducesExactly']
    for name in ('v123-backend-build.txt', 'v123-input-build.txt', 'v123-tests-build.txt'):
        path = TESTS / name
        content = path.read_text(encoding='utf-8-sig')
        assert 'error C' not in content and 'error LNK' not in content and 'Release' in content
        shutil.copy2(path, LOCAL / name)

    backend = ROOT / 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
    inp = INPUT / 'build/vs/Release/OpenCompositeInput.dll'
    shutil.copy2(backend, OUT / 'openvr_api.dll')
    shutil.copy2(inp, OUT / 'OpenCompositeInput.dll')
    exports = []
    for path, name in ((OUT / 'openvr_api.dll', 'OCUAFWPostAuditQueryV1'),
                       (OUT / 'OpenCompositeInput.dll', 'OCUAFWPostAuditEndV1')):
        with pefile.PE(str(path)) as pe:
            names = {e.name.decode('ascii') for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name}
            assert name in names, (path, name)
            exports.append(dict(file=path.name, sha256=sha(path), export=name, present=True))
    write(LOCAL / 'post-audit-exports.json', dict(passed=True, exports=exports))
    shutil.copy2(NATIVE / 'opencomposite-test.ini', OUT / 'opencomposite-test.ini')
    assert sha(OUT / 'opencomposite-test.ini') == sha(PREVIOUS / 'opencomposite-test.ini')
    settings = prior['testSettings']
    for key in ('afwSourceCanvasTest', 'afwSourceInputsTest', 'afwEnabled', 'aswEnabled',
                'dlssEnabled', 'dlaaEnabled', 'fsrEnabled', 'casEnabled', 'vrsEnabled'):
        assert settings[key] == 'false', key
    assert settings['supersampleRatio'] == '1.0'
    write(OUT / 'render-only-settings.json', dict(testSettings=settings))
    runner = INPUT / 'build/vs/Release/OCUAFWBindingReadinessSmoke.exe'
    result = smoke(OUT / 'openvr_api.dll', OUT / 'opencomposite-test.ini',
                   OUT / 'render-only-settings.json', LOCAL / 'full-resolution-config',
                   game, runner, True)

    reuse = read(TESTS / 'artifacts/v118-scene-transitions/local-validation/reused-proof.json')
    retained = []
    for entry in reuse['files']:
        path = ROOT / entry['path']
        if path.name in ('AFWFinishedEyeGeometry.h', 'AFWEngineEye.h'):
            continue
        assert sha(path) == entry['sha256'], path
        retained.append(path)
    retained_evidence = []
    for entry in reuse['evidence']:
        path = ROOT / entry['evidence']
        assert sha(path) == entry['sha256'], path
        retained_evidence.append(path)
    write(LOCAL / 'reused-proof.json', dict(
        scope='Unchanged previously audited world, depth, deferred and binding algorithms only',
        freshPostAuditAndControllerTests=True,
        files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in retained],
        evidence=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in retained_evidence]))

    paths = [ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor' / name for name in (
        'dx11compositor.cpp', 'AFWRenderOnly.h', 'AFWPostAuditContract.h',
        'AFWFinishedEyeGeometryContract.h', 'AFWFinishedEyePipelineContract.h', 'AFWFinishedEyeTiming.h')]
    paths += [INPUT / 'src' / name for name in (
        'Main.cpp', 'AFWEngineEye.h', 'AFWPostAuditTimer.h', 'AFWFinishedEyeGeometry.h',
        'AFWBodyProbe.h', 'AFWFinishedEyePipelineState.h', 'AFWFinishedEyePost.h',
        'AFWComputeCatalog.h', 'AFWComputeReadObserver.h', 'AFWDrawDetail.h',
        'AFWPostDrawAudit.h', 'AFWRenderDetail.h', 'AFWCopyLedger.h', 'AFWTransferObserver.h',
        'AFWColorClearObserver.h', 'AFWDepthClearObserver.h', 'AFWFinalColorHooks.h')]
    paths += [INPUT / 'tests' / name for name in (
        'AFWPostAuditTests.cpp', 'AFWDrawDetailTests.cpp', 'AFWTransferObserverTests.cpp',
        'AFWRenderOnlyTests.cpp', 'AFWFinishedEyePipelineTests.cpp',
        'AFWFinishedEyeDepthTests.cpp', 'AFWFinishedFrameTimingTests.cpp')]
    paths += [INPUT / 'CMakeLists.txt'] + [TESTS / name for name in (
        'prepare_afw_v123.py', 'deploy_afw_v123.ps1', 'archive_afw_v123.ps1',
        'restore_afw_after_v123.ps1', 'smoke_afw_config.py', 'afw_render_only_report.py',
        'test_afw_render_only_report.py', 'afw_post_budget_report.py',
        'test_afw_post_budget_report.py', 'afw_post_draw_report.py', 'test_afw_post_draw_report.py')]
    for path in paths:
        target = OUT / 'checkpoint' / path.relative_to(ROOT)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
    files = paths + retained + retained_evidence + [backend, inp, runner]
    files += [p for p in (OUT / 'checkpoint').rglob('*') if p.is_file()]
    files += [p for p in LOCAL.rglob('*') if p.is_file() and p.name != 'final-validation-manifest.json']
    files += [OUT / name for name in ('openvr_api.dll', 'OpenCompositeInput.dll',
              'opencomposite-test.ini', 'render-only-settings.json', 'installed-shader-integrity-before.json')]
    external = [game / 'SkyrimVR.exe', game / 'Data/SKSE/Plugins/AFWEngineEye.ini']
    write(LOCAL / 'final-validation-manifest.json', dict(
        version='V123', passed=True, hardwareAndWARP=True,
        fullConfiguredResolution=True, supersampleRatio='1.0', configurationPassed=result['passed'],
        sourceCanvasEnabled=False, sourceInputsEnabled=False, warpGeneration=False, playerSO=False,
        nativeReferenceIncluded=True, balancedPhases=6, blockPairs=512, settleSamples=120,
        postAuditPairs=72, instrumentedPairsExcluded=True, postRenderingPolicyChanged=False,
        postBoundary='world_return_to_first_submit_or_player_return', nestedCostsExclusive=True,
        wholeSingleEyePipelineComplete=False, toneExposureBloomRetained=True, appGPUBusyTime=False,
        files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in dict.fromkeys(files)],
        externalFiles=[dict(path=str(p), sha256=sha(p)) for p in external]))
    print('V123 frozen: unchanged V122 rendering; 72 excluded post diagnostic pairs; full native grid.')


if __name__ == '__main__':
    main()
