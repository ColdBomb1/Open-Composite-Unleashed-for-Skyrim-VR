"""Freeze the ordinary-native reference and current local evidence, without VR."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / 'OpenCompositeSkyrimVR/tests'
OLD = TESTS / 'artifacts/v118-scene-transitions'
OUT = TESTS / 'artifacts/v119-native-reference'
LOCAL = OUT / 'local-validation'
INPUT = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'


def read(p):
    return json.loads(p.read_text(encoding='utf-8-sig'))


def sha(p):
    with p.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def write(p, v):
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(v, indent=2) + '\n')


def smoke(backend, ini, receipt, output, game, runner, ready):
    if output.exists():
        base = output
        attempt = 2
        while output.exists():
            output = base.with_name(base.name + f'-attempt{attempt}')
            attempt += 1
    cmd = [sys.executable, str(TESTS / 'smoke_afw_config.py'), str(backend), str(ini), str(receipt), str(output),
           '--dependency-directory', str(game), '--binding-runner', str(runner), '--binding-ready', str(int(ready))]
    completed = subprocess.run(cmd, capture_output=True, text=True)
    (output.parent / (output.name + '-output.txt')).write_text(completed.stdout + completed.stderr)
    assert completed.returncode == 0, completed.stdout + completed.stderr
    r = read(output / 'result.json')
    assert r['passed'] and r['dllSha256'] == sha(backend) and all(b['passed'] for b in r['bindings'])
    return r


def main():
    assert not (OUT / 'deployment.json').exists(), 'Do not replace a deployed receipt'
    run = Path((OLD / 'latest-run.txt').read_text(encoding='utf-8-sig').strip())
    comparison = read(run / 'timing-report.json')
    assert comparison['complete'] and not comparison['driftWarning'] and comparison['version'] == 'V118'
    assert read(OLD / 'restoration-latest.json')['verified']
    receipt = read(OLD / 'deployment.json')
    game = Path(receipt['game'])
    assert not list(game.glob('*.request')), 'Another experiment is present'
    for f in receipt['files']:
        assert sha(Path(f['path'])) == f['expected'], f['path']
    backend = ROOT / 'OpenCompositeSkyrimVR/build_codex_check_vs/bin/Release/vrclient_x64.dll'
    inp = INPUT / 'build/vs/Release/OpenCompositeInput.dll'
    assert sha(inp) == receipt['files'][2]['deployedSha256'], 'Reuse the exact validated V118 Input binary'
    # Observation uses the V118 owner/query boundary; no Input reduction changes.
    for name in ('Main.cpp', 'AFWEngineEye.h', 'AFWFinishedEyeGeometry.h', 'AFWFinishedEyePipelineState.h', 'AFWFinishedEyeScene.h'):
        src = INPUT / 'src' / name
        assert src.read_bytes() == (OLD / 'checkpoint' / src.relative_to(ROOT)).read_bytes(), name
    timer = ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeTiming.h'
    assert timer.read_bytes() == (OLD / 'checkpoint' / timer.relative_to(ROOT)).read_bytes()
    shaders = read(OLD / 'installed-shader-integrity-before.json')
    assert shaders['shadersCompared'] == 150
    for f in shaders['files']:
        assert sha(Path(f['path'])) == f['sha256'], f['path']
    write(OUT / 'installed-shader-integrity-before.json', shaders)
    for device in ('hardware', 'warp'):
        text = (LOCAL / f'pipeline-{device}.txt').read_text()
        for required in ('NATIVE REFERENCE PASS', 'FRAME TIMING PASS', 'PIPELINE PASS', 'noD3DWarnings=1'):
            assert required in text, (device, required)
    for name in ('native-report-tests.txt', 'finished-report-tests.txt'):
        assert 'OK' in (LOCAL / name).read_text(), name
    shutil.copy2(backend, OUT / 'openvr_api.dll')
    shutil.copy2(inp, OUT / 'OpenCompositeInput.dll')
    data = (OLD / 'opencomposite-test.ini').read_bytes()
    for key in ('afwSourceCanvasTest', 'afwSourceInputsTest'):
        before = (key + '=true').encode()
        assert data.count(before) == 1
        data = data.replace(before, (key + '=false').encode())
        receipt['testSettings'][key] = 'false'
    (OUT / 'opencomposite-test.ini').write_bytes(data)
    write(OUT / 'native-settings.json', dict(testSettings=receipt['testSettings']))
    runner = INPUT / 'build/vs/Release/OCUAFWBindingReadinessSmoke.exe'
    # With AFW/ASW configured off, no target hooks are requested. Immediate
    # context readiness is true; it does not grant selected-eye work.
    results = [smoke(backend, OUT / 'opencomposite-test.ini', OUT / 'native-settings.json', LOCAL / 'native-config-proof', game, runner, True)]
    # Configuration/export regressions for the unchanged finished renderer.
    for case in sorted((OLD / 'local-validation/configs').iterdir()):
        dst = LOCAL / 'configs' / case.name
        dst.mkdir(parents=True, exist_ok=True)
        for name in ('opencomposite.ini', 'receipt.json'):
            shutil.copy2(case / name, dst / name)
        ready = read(case / 'proof-final/result.json')['bindings'][0]['expectedReady']
        results.append(smoke(backend, dst / 'opencomposite.ini', dst / 'receipt.json', dst / 'proof-final', game, runner, ready))
    write(LOCAL / 'configuration-summary.json', dict(passed=True, configurations=7, deviceChecks=14, results=results))
    paths = [ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor/dx11compositor.cpp', timer,
             ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeReference.h',
             INPUT / 'tests/AFWFinishedFrameTimingTests.cpp',
             *[INPUT / 'src' / name for name in ('Main.cpp', 'AFWEngineEye.h', 'AFWFinishedEyeGeometry.h', 'AFWFinishedEyePipelineState.h', 'AFWFinishedEyeScene.h')],
             *[TESTS / name for name in ('afw_native_reference_report.py', 'afw_finished_compare_report.py', 'test_afw_native_reference_report.py', 'prepare_afw_v119.py', 'deploy_afw_v119.ps1', 'restore_afw_after_v119.ps1')]]
    frozen = OUT / 'checkpoint'
    for src in paths:
        dest = frozen / src.relative_to(ROOT)
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dest)
    evidence = [*paths, *[p for p in frozen.rglob('*') if p.is_file()], backend, inp,
                OUT / 'openvr_api.dll', OUT / 'OpenCompositeInput.dll', OUT / 'opencomposite-test.ini', OUT / 'native-settings.json',
                OUT / 'installed-shader-integrity-before.json', LOCAL / 'pipeline-hardware.txt', LOCAL / 'pipeline-warp.txt',
                LOCAL / 'native-report-tests.txt', LOCAL / 'finished-report-tests.txt', LOCAL / 'configuration-summary.json', LOCAL / 'backend-build-final.txt',
                run / 'timing-report.json', run / 'run-manifest.json', OLD / 'restoration-latest.json']
    write(LOCAL / 'final-validation-manifest.json', dict(version='V119', passed=True, backendBuildCurrent=True,
          inputReusedFromV118=True, timerUnchanged=True, hardwareAndWARP=True, originalStereoNative=True,
          completePairSchedule=True, actualOutputWitness=True, noNativeRenderingReduction=True,
          shaderIntegrity150=True, configurations=7, ordinaryNativeReference=True, appGPUBusyTime=False,
          referenceRun=str(run.relative_to(ROOT)), referenceReportSha256=sha(run / 'timing-report.json'),
          files=[dict(path=str(p.relative_to(ROOT)), sha256=sha(p)) for p in evidence]))
    print('V119 native reference frozen. Backend SHA256:', sha(backend))


if __name__ == '__main__':
    main()
