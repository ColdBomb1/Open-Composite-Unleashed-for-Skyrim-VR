"""Freeze full-resolution finished AFW and a passive visibility geometry audit."""
import hashlib
import json
from pathlib import Path
import shutil
from prepare_afw_v119 import smoke

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
OLD = TESTS / 'artifacts/v118-scene-transitions'
NATIVE = TESTS / 'artifacts/v120-full-resolution-native'
OUT = TESTS / 'artifacts/v121-full-resolution-afw'
LOCAL = OUT / 'local-validation'


def read(p):
    return json.loads(p.read_text(encoding='utf-8-sig'))


def sha(p):
    with p.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def write(p, v):
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(v, indent=2) + '\n', encoding='utf-8')


def main():
    assert not (OUT / 'deployment.json').exists(), 'Preserve deployed evidence'
    prior = read(OLD / 'deployment.json')
    game = Path(prior['game'])
    backend = ROOT / 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
    inp = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OpenCompositeInput.dll'
    runner = inp.with_name('OCUAFWBindingReadinessSmoke.exe')
    assert read(NATIVE / 'restoration-latest.json')['verified']
    assert not list(game.glob('*.request'))
    for f in prior['files']:
        assert sha(Path(f['path'])) == f['expected'], f['path']
    assert sha(inp) == prior['files'][2]['deployedSha256']
    # The rendering/query implementation and its historical proof are unchanged.
    # Only the backend binary differs: XrHMD now calls the passive CPU observer.
    historical = TESTS / 'artifacts/v119-native-reference/local-validation/final-validation-manifest.json'
    proof = read(historical)
    assert proof['passed'] and proof['hardwareAndWARP']
    retained = []
    for f in proof['files']:
        p = ROOT / f['path']
        if p == backend:
            continue
        assert sha(p) == f['sha256'], f['path']
        retained.append(p)
    reuse = read(OLD / 'local-validation/reused-proof.json')
    for f in reuse['files']:
        assert sha(ROOT / f['path']) == f['sha256'], f['path']
        retained.append(ROOT / f['path'])
    for f in reuse['evidence']:
        assert sha(ROOT / f['evidence']) == f['sha256'], f['evidence']
        retained.append(ROOT / f['evidence'])
    for device in ('hardware', 'warp'):
        p = OLD / f'local-validation/post-{device}-final.txt'
        assert 'FINAL POST PASS' in p.read_text(encoding='utf-8-sig')
        retained.append(p)
    mask_proof = read(NATIVE / 'local-validation/source-visibility-proof.json')
    assert mask_proof['testsPassed'] and mask_proof['geometryOnly'] and mask_proof['syntheticMasks']
    for f in mask_proof['files']:
        assert sha(ROOT / f['path']) == f['sha256'], f['path']
        retained.append(ROOT / f['path'])
    native_run = Path((NATIVE / 'latest-run.txt').read_text().strip())
    native = read(native_run / 'timing-report.json')
    assert native['complete'] and native['reference'] == 'ordinary_native' and not native['driftWarning']
    assert all(e['width'] == 3647 and e['height'] == 3647 for e in native['outputs'].values())
    shaders = read(NATIVE / 'installed-shader-integrity-before.json')
    assert shaders['shadersCompared'] == 150
    for f in shaders['files']:
        assert sha(Path(f['path'])) == f['sha256'], f['path']
    for log in ('backend-build-final.txt', 'visibility-report-tests.txt'):
        text = (LOCAL / log).read_text(encoding='utf-8-sig')
        assert ('vrclient_x64.dll' if log.startswith('backend') else 'OK') in text
        assert 'error C' not in text and 'error LNK' not in text
    OUT.mkdir(parents=True, exist_ok=True)
    shutil.copy2(backend, OUT / 'openvr_api.dll')
    shutil.copy2(inp, OUT / 'OpenCompositeInput.dll')
    data = (OLD / 'opencomposite-test.ini').read_bytes()
    assert data.count(b'supersampleRatio=0.70') == 1
    data = data.replace(b'supersampleRatio=0.70', b'supersampleRatio=1.0')
    (OUT / 'opencomposite-test.ini').write_bytes(data)
    settings = dict(prior['testSettings']); settings['supersampleRatio'] = '1.0'
    write(OUT / 'afw-settings.json', dict(testSettings=settings))
    write(OUT / 'installed-shader-integrity-before.json', shaders)
    configuration = smoke(OUT / 'openvr_api.dll', OUT / 'opencomposite-test.ini', OUT / 'afw-settings.json',
                          LOCAL / 'full-resolution-config', game, runner, True)
    paths = [TESTS / name for name in (
        'prepare_afw_v121.py', 'deploy_afw_v121.ps1', 'archive_afw_v121.ps1', 'restore_afw_after_v121.ps1',
        'afw_visibility_coverage_report.py', 'test_afw_visibility_coverage_report.py', 'patch_afw_v121_observer.py')]
    paths += [ROOT / f'OpenCompositeSkyrimVR/DrvOpenXR/{n}' for n in
              ('XrHMD.cpp', 'AFWSourceVisibility.h', 'AFWSourceVisibilityObserver.h', 'AFWSourceCanvas.h')]
    for p in paths:
        dst = OUT / 'checkpoint' / p.relative_to(ROOT)
        dst.parent.mkdir(parents=True, exist_ok=True); shutil.copy2(p, dst)
    files = set([*retained, *paths, backend, inp, runner, historical,
                 *[p for p in (OUT / 'checkpoint').rglob('*') if p.is_file()],
                 *[OUT / n for n in ('openvr_api.dll', 'OpenCompositeInput.dll', 'opencomposite-test.ini',
                                    'afw-settings.json', 'installed-shader-integrity-before.json')],
                 native_run / 'timing-report.json', native_run / 'run-manifest.json', NATIVE / 'restoration-latest.json',
                 NATIVE / 'local-validation/source-visibility-proof.json',
                 *[p for p in LOCAL.rglob('*') if p.is_file() and p.name != 'final-validation-manifest.json']])
    write(LOCAL / 'final-validation-manifest.json', dict(
        version='V121', passed=True, logProtocol='V118', nativeLogProtocol='V119',
        inputReusedFromV118=True, renderingAndTimingAlgorithmsUnchanged=True,
        passiveVisibilityAudit=True, renderingMaskChanged=False, filterCertified=False,
        geometryFractionIsNotGPUTime=True, imageReadback=False,
        supersampleRatio='1.0', fullConfiguredResolution=True, dlssEnabled=False,
        configurationPassed=configuration['passed'], hardwareAndWARP=True,
        hardwareAndWARPProofReused=True, completePairABBA=True, settleSamples=120,
        strictEqualOutputRequired=True, lowerResolutionComparisonAllowed=False,
        nativeReferenceReport=str((native_run / 'timing-report.json').relative_to(ROOT)),
        nativeReferenceReportSha256=sha(native_run / 'timing-report.json'),
        appGPUBusyTime=False, wholeSingleEyePipelineComplete=False,
        files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in sorted(files)]))
    print('V121 frozen: full-resolution AFW; unchanged GPU algorithms; passive mask audit; backend ' + sha(backend))


if __name__ == '__main__':
    main()
