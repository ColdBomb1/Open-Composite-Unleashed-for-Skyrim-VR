"""Verify offline camera shader bank and direct finished-image submission.

Does not launch Skyrim or modify installed shaders/cache/binaries/configuration.
The fixtures are GPU contract tests, not a runtime coverage/readiness proof.
"""
import hashlib
import json
from pathlib import Path
import re
import subprocess
from datetime import datetime

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v125-single-eye-domain'
INPUT = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput'
GAME = Path('C:/SteamLibrary2/steamapps/common/SkyrimVR')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def values(line):
    return dict(re.findall(r'(\w+)=([^\s]+)', line))


def installed_sources():
    manifest = json.loads((BASE / 'compact-shaders/shader-domain-manifest.json').read_text())
    checked = []
    for source in manifest['nativeFiles']:
        relative = Path(source['path'])
        expected = source['sha256']
        assert sha(GAME / 'Data/Shaders' / relative) == expected, f'Installed source changed: {relative}'
        assert sha(BASE / 'compact-shaders/native' / relative) == expected, f'Frozen source changed: {relative}'
        checked.append(source)
    return checked


def baseline():
    receipt = json.loads((BASE / 'restoration-latest.json').read_text())
    # Baseline paths are deliberately explicit; never discover files by scanning
    # Vortex or the entire artifact tree.
    files = {
        GAME / 'openvr_api.dll': '8b8e5742147af9087d366df330faca13441e0670de22c7f3be672688c3ead428',
        GAME / 'opencomposite.ini': 'fe412b63dd535e2969a5edf2c2679f6e7c9f07599a250749e2cf2399be981d4c',
        GAME / 'Data/SKSE/Plugins/OpenCompositeInput.dll': '5e6d42e854be134ac5dc9d16864f7249893adb9b915738818fec26b73da3109d',
    }
    checked = []
    for path, expected in files.items():
        assert sha(path) == expected, f'Baseline changed: {path}'
        checked.append(dict(path=str(path), sha256=expected))
    assert not (GAME / 'Data/SKSE/Plugins/AFWTargetDomainAudit.dll').exists()
    return dict(files=checked, restoredReceiptSHA256=sha(BASE / 'restoration-latest.json'), receipt=receipt)


def main():
    sources_before = installed_sources()
    baseline_before = baseline()
    out = BASE / ('compact-boundaries-' + datetime.now().strftime('%Y%m%d-%H%M%S-%f'))
    out.mkdir()
    cache = out / 'shader-cache'
    shader_exe = INPUT / 'build/vs/Release/OCUAFWCompactDomainTests.exe'
    present_exe = INPUT / 'build/vs/Release/OCUAFWCompactPresentationTests.exe'
    runs = []
    # One fresh cache is shared by devices and repeat executions. Only the
    # deliberate corrupted fixture entry is recompiled in warm executions.
    for device, repeat in (('hardware', False), ('hardware', True), ('warp', False)):
        command = [str(shader_exe), str(BASE / 'compact-shaders'), device, str(cache)]
        p = subprocess.run(command, capture_output=True, text=True, timeout=60)
        tag = f'{device}-' + ('warm' if repeat else 'first')
        (out / f'shaders-{tag}.txt').write_text(p.stdout + p.stderr)
        assert p.returncode == 0, p.stdout + p.stderr
        bank_line = next(line for line in p.stdout.splitlines() if line.startswith('COMPACT SHADER BANK PASS'))
        domain_line = next(line for line in p.stdout.splitlines() if line.startswith('COMPACT DOMAIN PASS'))
        identity_line = next(line for line in p.stdout.splitlines() if line.startswith('COMPACT SHADER BANK IDENTITY'))
        bank, domain, identity = values(bank_line), values(domain_line), values(identity_line)
        assert bank['gpuCameraFrames'] == '12' and bank['warmCompilations'] == '0' and bank['repairedCompilations'] == '1'
        assert all(bank[k] == '1' for k in ('noNativeFallback', 'completePairRequired', 'bytecodeIdentity', 'contentCacheInvalidation'))
        assert domain['materialPairs'] == '10' and domain['cases'] == '24' and domain['noD3DWarnings'] == '1'
        assert domain['nativeBytecodeUnchanged'] == '1' and domain['actualFinalPostPixels'] == '1'
        if device == 'hardware' and not repeat:
            assert bank['coldCompilations'] == '2' and domain['materialCameraCompilations'] == '20'
        else:
            assert bank['coldCompilations'] == '0' and domain['materialCameraCompilations'] == '0'
        runs.append(dict(device=device, repeat=repeat, shaderBank=bank, coordinates=domain, identity=identity))
    presentations = []
    for device in ('hardware', 'warp'):
        p = subprocess.run([str(present_exe), device], capture_output=True, text=True, timeout=60)
        (out / f'presentation-{device}.txt').write_text(p.stdout + p.stderr)
        assert p.returncode == 0, p.stdout + p.stderr
        result = values(p.stdout)
        assert result['gpuPairs'] == '12' and result['postShaderInvocations'] == '0'
        assert all(result[k] == '1' for k in ('encodedBytesExact', 'bothPhysicalSources', 'fullNativeGridFOV', 'separateAndArrayXR', 'bindingsUnchanged', 'noD3DWarnings'))
        presentations.append(result)
    tracked = [INPUT / 'src/AFWCompactShaderBank.h', INPUT / 'tests/AFWCompactDomainTests.cpp',
               INPUT / 'tests/AFWCompactPresentationTests.cpp', INPUT / 'CMakeLists.txt',
               ROOT / 'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWCompactPresentation.h', Path(__file__)]
    snapshots = out / 'sources'
    snapshots.mkdir()
    files = []
    for path in tracked:
        dest = snapshots / path.name
        dest.write_bytes(path.read_bytes())
        files.append(dict(path=str(path.relative_to(ROOT)), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    assert installed_sources() == sources_before
    assert baseline() == baseline_before
    report = dict(verified=True, shaderRuns=runs, presentationRuns=presentations,
                  executableSHA256=dict(shaders=sha(shader_exe), presentation=sha(present_exe)),
                  sources=files, installedShaderFilesUnchanged=len(sources_before), baselineVerified=baseline_before,
                  cachedShaderFiles=[dict(path=str(p.relative_to(out)), sha256=sha(p), bytes=p.stat().st_size)
                                     for p in sorted(cache.glob('*.afwshader'))],
                  deployed=False, runtimeReady=False, performanceSavingsMeasured=False,
                  limitations='Representative installed scene permutations and GPU contract fixtures only. '
                              'No live shader hook/cache enumeration, engine viewport/dispatch/history/UI integration '
                              'or actual OpenXR acquire/release test. Native physical grid/FOV and encoded-byte copies '
                              'are asserted in fixtures; source/partner completion receipts must come from live producers.')
    (out / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(dict(verified=True, artifact=str(out.relative_to(ROOT)), cachedShaderFiles=len(report['cachedShaderFiles']),
                         gpuShaderCameraFrames=36, gpuPresentationPairs=24, warmCameraCompilations=0,
                         postShaderInvocations=0, installedShaderFilesUnchanged=len(sources_before), deployed=False, runtimeReady=False)))


if __name__ == '__main__':
    main()
