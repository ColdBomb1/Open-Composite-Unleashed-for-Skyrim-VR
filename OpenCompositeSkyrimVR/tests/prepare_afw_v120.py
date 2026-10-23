"""Freeze the full configured-resolution native reference, reusing V119 code."""
import hashlib
import json
from pathlib import Path
import shutil
import sys
from prepare_afw_v119 import smoke

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
OLD = TESTS / 'artifacts/v119-native-reference'
OUT = TESTS / 'artifacts/v120-full-resolution-native'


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
    proof = read(OLD / 'local-validation/final-validation-manifest.json')
    assert proof['passed'] and proof['configurations'] == 7
    assert read(OLD / 'restoration-latest.json')['verified']
    for f in proof['files']:
        assert sha(ROOT / f['path']) == f['sha256'], f['path']
    game = Path(prior['game'])
    assert not list(game.glob('*.request'))
    for f in prior['files']:
        assert sha(Path(f['path'])) == f['expected'], f['path']
    shaders = read(OLD / 'installed-shader-integrity-before.json')
    assert shaders['shadersCompared'] == 150
    for f in shaders['files']:
        assert sha(Path(f['path'])) == f['sha256'], f['path']
    OUT.mkdir(parents=True, exist_ok=True)
    for name in ('openvr_api.dll', 'OpenCompositeInput.dll'):
        shutil.copy2(OLD / name, OUT / name)
    data = (OLD / 'opencomposite-test.ini').read_bytes()
    assert data.count(b'supersampleRatio=0.70') == 1
    data = data.replace(b'supersampleRatio=0.70', b'supersampleRatio=1.0')
    (OUT / 'opencomposite-test.ini').write_bytes(data)
    settings = dict(prior['testSettings']); settings['supersampleRatio'] = '1.0'
    write(OUT / 'native-settings.json', dict(testSettings=settings))
    write(OUT / 'installed-shader-integrity-before.json', shaders)
    runner = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe'
    result = smoke(OUT / 'openvr_api.dll', OUT / 'opencomposite-test.ini', OUT / 'native-settings.json',
                   OUT / 'local-validation/full-resolution-config', game, runner, True)
    paths = [TESTS / name for name in ('prepare_afw_v120.py', 'deploy_afw_v120.ps1',
                                      'restore_afw_after_v120.ps1', 'archive_afw_v120.ps1',
                                      'afw_native_reference_report.py')]
    for p in paths:
        dest = OUT / 'checkpoint' / p.relative_to(ROOT)
        dest.parent.mkdir(parents=True, exist_ok=True); shutil.copy2(p, dest)
    files = [*paths, *[p for p in (OUT / 'checkpoint').rglob('*') if p.is_file()],
             *[OUT / n for n in ('openvr_api.dll', 'OpenCompositeInput.dll', 'opencomposite-test.ini',
                                'native-settings.json', 'installed-shader-integrity-before.json')],
             OLD / 'local-validation/final-validation-manifest.json', OLD / 'restoration-latest.json']
    write(OUT / 'local-validation/final-validation-manifest.json', dict(version='V120', passed=True,
          nativeLogProtocol='V119', reusedV119RenderingAndTimingCode=True,
          supersampleRatio='1.0', fullConfiguredResolution=True, dlssEnabled=False,
          configurationPassed=result['passed'], hardwareAndWARP=True, configurations=1,
          originalStereoNative=True, sourceCanvasEnabled=False, noNativeRenderingReduction=True,
          lowerResolutionComparisonAllowed=False, appGPUBusyTime=False,
          reusedProof=str((OLD / 'local-validation/final-validation-manifest.json').relative_to(ROOT)),
          reusedProofSha256=sha(OLD / 'local-validation/final-validation-manifest.json'),
          files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in files]))
    print('V120 frozen: supersampleRatio=1.0; original stereo; exact V119 binary/timing code; DLSS off.')


if __name__ == '__main__':
    main()
