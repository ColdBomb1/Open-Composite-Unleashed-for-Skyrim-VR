"""Run an explicitly scoped AFW regression without the historical batch chain.

The baseline is evidence of local validation, not a successful headset run.
Unlisted source changes stop this runner for an impact review; they do not
silently trigger the full suite. Add a reviewed check for new behavior, or run
the full suite deliberately at an integration milestone. Never relabel old
test receipts as runs of a newly rebuilt binary. This tool does not deploy.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import subprocess
import time

from verify_afw_compact_boundaries import ROOT, INPUT, sha

ARTIFACTS = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts'
BASELINE = ARTIFACTS / 'v302-native-aliases'
CHECKS = {
    'material-inputs': dict(
        target='OCUAFWCompactInactiveInputTests',
        sources={'AFWCompactInactiveInputs.h', 'AFWNativeCoordinateDepth.h', 'AFWCompactInactiveInputTests.cpp'},
        reason='Optional input pruning must preserve active/unproven material bindings and expose their unresolved dependencies; shader math and frame interfaces are unchanged.',
        required={'passed': True, 'debugWarnings': 0, 'bindingStateRestored': True, 'optionalPruningCases': 4},
    ),
    'direct-stereo': dict(
        target='OCUAFWDirectStereoDrawTests', manifestArgument=False,
        sources={'AFWDirectStereoDraw.h', 'AFWDirectStereoPlans.h', 'AFWDirectStereoCompute.h',
                 'AFWDirectStereoDrawTests.cpp', 'CMakeLists.txt'},
        reason='New isolated native-coordinate draw/dispatch executors and their standalone build target; no live hook or existing rendering path is changed. Verify actual issued work, exact selected pixels, partner preservation, instance addressing, and state restoration.',
        files=[INPUT/'src'/name for name in ('AFWDirectStereoDraw.h', 'AFWDirectStereoPlans.h', 'AFWDirectStereoCompute.h')]
              + [INPUT/'tests/AFWDirectStereoDrawTests.cpp', INPUT/'CMakeLists.txt'],
        required={'passed': True, 'debugWarnings': 0, 'bindingStateRestored': True,
                  'selectedPixelsExact': True, 'partnerUntouched': True, 'cachedPlansTested': True,
                  'cases': 48, 'computeCases': 4, 'nativeGameIntegrated': False},
    ),
}


def read(path):
    return json.loads(path.read_text())


def plan(checks, baseline=BASELINE):
    evidence = read(baseline / 'verification.json')
    if not evidence.get('passed'):
        raise ValueError('The chosen local-validation baseline did not pass.')
    allowed = set().union(*(CHECKS[name]['sources'] for name in checks))
    changed = []
    fingerprints = {}
    for item in evidence['sourceFiles']:
        path = Path(item['path'])
        # Verify the historical source evidence before comparing current code.
        if sha(Path(item['snapshot'])) != item['sha256']:
            raise ValueError(f'Historical source snapshot changed: {path}')
        fingerprints[str(path)] = current = sha(path)
        if current != item['sha256']:
            if path.name not in allowed:
                raise ValueError(f'Impact review needed for {path}; no automatic full-suite run.')
            changed.append(dict(path=str(path), baselineSHA256=item['sha256'], currentSHA256=current))
    # New modules are absent from old snapshots; include them explicitly so an
    # unchanged baseline cannot accidentally omit the implementation under test.
    for name in checks:
        for path in CHECKS[name].get('files', []):
            fingerprints[str(path)] = sha(path)
    manifest = baseline / 'scene-job.json'
    if sha(manifest) != evidence['jobSHA256']:
        raise ValueError('Historical shader manifest changed.')
    return dict(localValidationBaseline=str(baseline), runtimeAcceptanceImplied=False,
                changedSources=changed, sourceFingerprints=fingerprints, checks=checks,
                impact={name: CHECKS[name]['reason'] for name in checks},
                manifest=dict(path=str(manifest), sha256=sha(manifest)),
                fullSuiteRun=False, deploymentAuthorized=False,
                harness=dict(path=str(Path(__file__).resolve()), sha256=sha(Path(__file__))))


def run(checks, output, baseline=BASELINE):
    report = plan(checks, baseline)
    output.mkdir(parents=True, exist_ok=False)
    start = time.monotonic()
    records = []

    def invoke(args, label):
        log = output / (label + '.txt')
        started = time.monotonic()
        with log.open('w') as stream:
            result = subprocess.run(list(map(str, args)), stdout=stream, stderr=subprocess.STDOUT)
        records.append(dict(command=list(map(str, args)), exitCode=result.returncode,
                            seconds=time.monotonic()-started, log=str(log), sha256=sha(log)))
        result.check_returncode()

    try:
        invoke(['cmake', '--build', INPUT/'build/vs', '--config', 'Release', '--target',
                'OpenCompositeInput', *(CHECKS[c]['target'] for c in checks), '--parallel', '4'], 'build')
        reports = []
        for name in checks:
            check = CHECKS[name]
            binary = INPUT/'build/vs/Release'/(check['target']+'.exe')
            for device in ('hardware', 'warp'):
                result = output/f'{name}-{device}.json'
                args = [binary, device]
                if check.get('manifestArgument', True):
                    args.append(baseline/'scene-job.json')
                invoke([*args, result], f'{name}-{device}')
                data = read(result)
                if any(data.get(k) != v for k, v in check['required'].items()):
                    raise ValueError(f'Targeted check failed: {result}')
                reports.append(dict(path=str(result), sha256=sha(result), binarySHA256=sha(binary), device=device))
        # Do not accept results if source changed while these checks ran.
        if report['sourceFingerprints'] != plan(checks, baseline)['sourceFingerprints']:
            raise ValueError('Source changed during targeted validation.')
        report.update(passed=True, reports=reports,
                      candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'))
    except Exception as error:
        report.update(passed=False, error=str(error))
        raise
    finally:
        report.update(commands=records, seconds=time.monotonic()-start,
                      timestamp=datetime.now().astimezone().isoformat())
        (output/'validation.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps({k: report[k] for k in ('passed', 'checks', 'seconds', 'fullSuiteRun', 'deploymentAuthorized')}, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('plan', 'run'))
    parser.add_argument('--check', choices=CHECKS, action='append', required=True)
    parser.add_argument('--baseline', type=Path, default=BASELINE)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    checks = list(dict.fromkeys(args.check))
    if args.action == 'plan':
        result = plan(checks, args.baseline)
        result.pop('sourceFingerprints')
        print(json.dumps(result, indent=2))
    else:
        if args.output is None:
            parser.error('--output is required for run (use a new directory).')
        run(checks, args.output, args.baseline)
