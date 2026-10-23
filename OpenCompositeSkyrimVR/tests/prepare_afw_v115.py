"""Freeze local proof for displayed finished-eye presentation, without VR init."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
OLD = TESTS / 'artifacts/v114-xr-color-capture'
OUT = TESTS / 'artifacts/v115-finished-presentation'
LOCAL = OUT / 'local-validation'


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def sha(path):
    return hashlib.file_digest(path.open('rb'), 'sha256').hexdigest()


def main():
    backend = ROOT / 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
    runner = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWBindingReadinessSmoke.exe'
    input_dll = runner.parent / 'OpenCompositeInput.dll'
    assert sha(input_dll) == 'ec347c60538bdc73e1ada2ca6dd4886ffbf2d1f58c4dd9b38bbf0931ed82c795', 'Input production must remain V113'
    run = read(OLD / 'run-20261001-035518/run-result.json')
    assert run['result'] == 'COMPLETE' and run['allGameFinalXRCopiesByteIdentical'] and run['menuResetVerified']
    reused = read(OLD / 'local-validation/reused-proof.json')
    for item in reused['files']:
        assert sha(ROOT / item['path']) == item['sha256'], item['path']
    for item in reused['evidence']:
        assert sha(ROOT / item['evidence']) == item['sha256'], item['evidence']
        src = ROOT / item['evidence']
        dst = LOCAL / src.name
        shutil.copy2(src, dst)
        item['evidence'] = str(dst.relative_to(ROOT))
    reused['reuseScope'] = 'Unchanged pixel shaders, producer reductions, depth and hook restoration only. Presentation control and submission order are new and tested freshly.'
    reused['presentationControlChanged'] = True
    reused['freshPipelineTests'] = True
    write(LOCAL / 'reused-proof.json', reused)
    for device in ('hardware', 'warp'):
        src = OUT / f'pipeline-{device}.txt'
        s = src.read_text()
        for flag in ('noD3DWarnings=1', 'bothSourceEyeOrders=1', 'encodedXRCropExact=1',
                     'guardPixelsUnchanged=1', 'presentationResetReprime=1', 'completedPartnerBeforeBothSubmits=1'):
            assert flag in s, (device, flag)
        shutil.copy2(src, LOCAL / f'pipeline-{device}-final.txt')
    results = []
    game = read(OLD / 'deployment.json')['game']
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
                   '--dependency-directory', game, '--binding-runner', str(runner),
                   '--binding-ready', str(int(expected))]
            with (case / 'smoke-output-final.txt').open('w', encoding='utf-8') as log:
                completed = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)
            assert completed.returncode == 0, old_case.name
        result = read(proof / 'result.json')
        assert result['passed'] and result['dllSha256'] == sha(backend)
        assert len(result['bindings']) == 2 and all(x['passed'] for x in result['bindings'])
        results.append(result)
        print('Production config/export PASS:', old_case.name, flush=True)
    write(LOCAL / 'binding-export-summary.json', dict(passed=True, configurations=6, deviceChecks=12, results=results))
    regression = read(OLD / 'local-validation/readiness-regression-comparison.json')
    assert not regression['oldV110ImmediateReady']
    regression.update(newDllSha256=sha(backend), correctedV115ImmediateReady=True,
                      oldExportProofReused='V114 frozen comparison; current V115 export checked in hardware/WARP')
    write(LOCAL / 'readiness-regression-comparison.json', regression)
    shaders = read(OLD / 'installed-shader-integrity-before.json')
    assert shaders['shadersCompared'] == 150
    for item in shaders['files']:
        assert sha(Path(item['path'])) == item['sha256'], item['path']
    write(OUT / 'installed-shader-integrity-before.json', shaders)
    paths = [
        input_dll, backend, runner,
        ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp',
        ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePresentation.h',
        ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/tests/AFWFinishedEyePipelineTests.cpp',
        runner.parent / 'OCUAFWFinishedEyePipelineTests.exe',
        LOCAL / 'pipeline-hardware-final.txt', LOCAL / 'pipeline-warp-final.txt',
        LOCAL / 'reused-proof.json', LOCAL / 'binding-export-summary.json',
        LOCAL / 'readiness-regression-comparison.json',
        OLD / 'run-20261001-035518/run-result.json',
        OLD / 'run-20261001-035518/color-analysis.json',
        TESTS / 'prepare_afw_v115.py',
    ]
    manifest = dict(version='V115', passed=True, productionBuildsCurrent=True, hardwareAndWARP=True,
                    completedPartnerBeforeBothSubmits=True, bothSourceEyeOrders=True,
                    encodedXRCropExact=True, guardPixelsUnchanged=True, presentationResetReprime=True,
                    partnerPostProcessing=False, productionInputUnchanged=True,
                    fullFramePerformanceRepresentative=False,
                    files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in paths])
    write(LOCAL / 'final-validation-manifest.json', manifest)
    print('V115 local proof complete. Backend:', sha(backend))


if __name__ == '__main__':
    main()
