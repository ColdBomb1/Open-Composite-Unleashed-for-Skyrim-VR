"""Cross-check the C++ creation contract against archived x64 dimension production."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
from afw_native_target_replay import BASE, CODE, ROOT, compare, configuration, replay


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    out = BASE / 'offline-target-replay'
    out.mkdir(exist_ok=True)
    code = CODE.read_bytes()
    observed_path = BASE / 'run-20261002-085413-824/target-domain-report-resolved.json'
    observed = json.loads(observed_path.read_text())
    native = replay(code, configuration(3647, 3647))
    qualifications = [compare(native, observed, g) for g in (1, 2)]
    assert all(q['complete'] and len(q['matched']) == 104 and len(q['excluded']) == 10 for q in qualifications)
    input_rows, expected_rows = [], []
    for width, height in ((3647, 3647), (2000, 2000), (2432, 2432), (1440, 1700), (97, 53), (53, 97), (128, 64)):
        config = configuration(width, height)
        for mode, compact in (('native', False), ('compact', True)):
            before = replay(code, config, compact)
            after = replay(code, config, compact, compact)
            # The native machine-code replay is independent of the compiled
            # property contract. Only independent width overrides are proposed;
            # all other props are passed exactly as produced by native code.
            for src, dst in zip(before['targets'], after['targets'], strict=True):
                assert (src['kind'], src['id']) == (dst['kind'], dst['id'])
                if src['kind']:
                    assert src == dst
                    continue
                input_rows.append(f"{mode} {width} {height} {src['id']} {src['props']}")
                expected_rows.append(f"{mode} {width} {height} {dst['id']} {dst['props']}")
    fixture = out / 'native-instruction-properties.tsv'
    fixture.write_text('\n'.join(input_rows) + '\n', encoding='ascii')
    binary = ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/build/vs/Release/OCUAFWCompactCreationTests.exe'
    devices = []
    for device in ('hardware', 'warp'):
        output = out / f'creation-properties-{device}.tsv'
        p = subprocess.run([str(binary), device, str(fixture), str(output)], capture_output=True, text=True)
        (out / f'creation-{device}.txt').write_text(p.stdout + p.stderr)
        assert p.returncode == 0, p.stdout + p.stderr
        assert output.read_text().splitlines() == expected_rows, 'Compiled creation contract differs from instruction replay'
        assert all(x in p.stdout for x in ('COMPACT CREATION PASS', 'actualAliasViews=1', 'aliasPixelReadback=1', 'noD3DWarnings=1', 'liveReady=0'))
        devices.append(dict(device=device, success=True, output=p.stdout.strip(), propertiesSHA256=sha(output)))
    checks = []
    for pattern, count in (('test_afw_target_domain_report.py', 12), ('test_afw_native_target_replay.py', 7)):
        p = subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', str(ROOT / 'OpenCompositeSkyrimVR/tests'), '-p', pattern, '-v'], capture_output=True, text=True)
        (out / (pattern.replace('.py', '.txt'))).write_text(p.stdout + p.stderr)
        assert p.returncode == 0 and f'Ran {count} tests' in p.stderr, p.stdout + p.stderr
        checks.append(dict(pattern=pattern, tests=count, passed=True))
    paths = [Path(__file__), Path(__file__).with_name('afw_native_target_replay.py'),
             Path(__file__).with_name('afw_target_domain_report.py'),
             Path(__file__).with_name('test_afw_native_target_replay.py'),
             Path(__file__).with_name('test_afw_target_domain_report.py'),
             ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWCompactCreationDomain.h',
             ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/tests/AFWCompactCreationTests.cpp',
             ROOT / 'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/CMakeLists.txt']
    source_dir = out / 'sources'
    source_dir.mkdir(exist_ok=True)
    sources = []
    for path in paths:
        dest = source_dir / path.name
        dest.write_bytes(path.read_bytes())
        sources.append(dict(path=str(path.relative_to(ROOT)), sha256=sha(path), snapshot=str(dest.relative_to(out))))
    result = dict(verified=True, baselineDimensionsMatchedPerGeneration=[len(q['matched']) for q in qualifications],
                  baselineExclusionsPerGeneration=[q['excluded'] for q in qualifications],
                  replayedGrids=7, propertyRows=len(input_rows), gpuDevices=devices, tests=checks,
                  codeSHA256=sha(CODE), observationSHA256=sha(observed_path), executableSHA256=sha(binary),
                  sources=sources, deployed=False, runtimeReady=False, performanceSavingsMeasured=False,
                  limits='Modeled globals and intercepted native caller instructions, not execution of game callees. '
                         'GPU views are independent contract fixtures, not observations of actual Skyrim alias views. '
                         'No shader/camera/history/dispatch/UI/submission readiness is implied.')
    (out / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(dict(verified=True, matchedNativeDimensionsPerGeneration=[104, 104], propertyRows=len(input_rows),
                         gpuDevices=2, tests=19, deployed=False, runtimeReady=False)))


if __name__ == '__main__':
    main()
