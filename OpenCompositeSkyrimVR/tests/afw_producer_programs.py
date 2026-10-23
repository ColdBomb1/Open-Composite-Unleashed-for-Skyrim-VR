"""V291: reuse prepared producer shaders and layouts across frame generations."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_history_storage as previous
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v291-producer-programs'
PRIOR = BASE.parent/'v290-history-storage'
suite = previous.suite
read, write = previous.read, previous.write
_configure, _prepare, _test_ui = previous.configure, previous.prepare, previous.test_ui
_verify, _bridge, _collect, _deploy = previous.verify, previous.verify_bridge, previous.collect, previous.deploy


def configure():
    previous.BASE = BASE
    previous.PRIOR = PRIOR
    _configure()
    suite.REGRESSION = BASE.parent/'v291-regression'
    suite.owned.capture.VERSION = 291
    suite.owned.capture.verify = verify
    suite.CHANGED |= {'AFWCompactDepthStream.h', 'AFWCompactStereoInstances.h', 'AFWCompactSceneDraw.h',
        'AFWCompactRasterPass.h', 'AFWCompactSceneTrial.h', 'AFWCompactManifestTests.cpp',
        'AFWCompactSceneTrialTests.cpp', 'AFWCompactStereoInstanceTests.cpp', 'AFWWaterHistoryFixture.h'}


def prepare():
    job = _prepare()
    job['reusableProducerPrograms'] = True
    job['candidateDefinition'] = ('V291 bounded reuse of immutable producer shaders/layouts with fresh generation admission; '
        'V290 history leases and V288 water/player/UI retained; native renderer retained; no performance claim')
    write(BASE/'scene-job.json', job)
    return job


def test_ui():
    _test_ui()
    binary = INPUT/'build/vs/Release/OCUAFWCompactStereoInstanceTests.exe'
    reports = []
    for device in ('hardware', 'warp'):
        report = BASE/f'program-layout-{device}.json'
        suite.private.invoke([binary, device, report], BASE/f'program-layout-{device}.txt')
        reports.append(dict(path=str(report), sha256=sha(report)))
    write(BASE/'program-layout-proof.json', dict(binary=str(binary), binarySHA256=sha(binary), reports=reports))
    with (BASE/'producer-program-tests.txt').open('w') as log:
        subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', str(Path(__file__).parent),
            '-p', 'test_afw_producer_programs.py'], check=True, stdout=log, stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed'] = set(kwargs.get('extra_allowed', ())) | {'reusableProducerPrograms'}
    kwargs['extra_sources'] = list(kwargs.get('extra_sources', ())) + [Path(__file__), Path(__file__).with_name('test_afw_producer_programs.py')]
    kwargs['extra_sources'] += [INPUT/'src'/name for name in ('AFWCompactStereoInstances.h', 'AFWCompactSceneDraw.h', 'AFWCompactRasterPass.h')]
    kwargs['extra_sources'] += [INPUT/'tests'/name for name in ('AFWCompactSceneTrialTests.cpp', 'AFWCompactStereoInstanceTests.cpp', 'AFWWaterHistoryFixture.h')]
    kwargs['extra_assets'] = list(kwargs.get('extra_assets', ())) + [BASE/'producer-program-tests.txt', BASE/'program-layout-proof.json']
    kwargs['extra_assets'] += [BASE/f'program-layout-{device}.json' for device in ('hardware', 'warp')]
    return _bridge(**kwargs)


def verify():
    configure()
    proof = read(BASE/'program-layout-proof.json')
    assert sha(Path(proof['binary'])) == proof['binarySHA256']
    for report in proof['reports']:
        assert sha(Path(report['path'])) == report['sha256']
    for device in ('hardware', 'warp'):
        assert read(suite.REGRESSION/f'manifest-{device}.json')['producerProgramPolicyTested']
        assert read(suite.REGRESSION/f'scene-{device}.json')['producerProgramReuseFrames'] == 66
        assert read(BASE/f'program-layout-{device}.json')['passed']
    assert '\nOK\n' in (BASE/'producer-program-tests.txt').read_text()
    _verify()


def program_evidence(rows):
    rows = list(rows)
    headers = [r for _, r in rows if r.get('event') == 'header']
    ends = [(run, r['frame']) for run, r in rows if r.get('event') == 'frame_end' and r.get('colorFrame')]
    frames = [(run, r['frame'], r['report'].get('producerPrograms', {})) for run, r in rows
        if r.get('event') == 'depth_stream_end' and (run, r.get('frame')) in set(ends)]
    valid = bool(headers) and all(r.get('reusableProducerPrograms') is True for r in headers)
    valid &= len(ends) == len(set(ends)) == len(frames) == 4 and {(run, f) for run, f, _ in frames} == set(ends)
    for _, _, r in frames:
        valid &= r.get('enabled') is True and r.get('continuousProducer') is False and r.get('performanceMeasured') is False
        counts = [r.get(k) for k in ('preparations', 'hits', 'retainedReuses', 'epochs', 'evictions', 'entries')]
        if any(type(v) is not int or v < 0 for v in counts):
            valid = False
            continue
        p, h, reuse, epochs, evictions, entries = counts
        valid &= 0 < entries <= 128 and p >= entries and h >= reuse and epochs == p + reuse
        valid &= evictions == 0
    if frames:
        reuse = frames[-1][2].get('retainedReuses')
        valid &= type(reuse) is int and reuse > 0
        for a, b in zip(frames, frames[1:]):
            valid &= all(type(a[2].get(k)) is int and type(b[2].get(k)) is int and a[2][k] <= b[2][k]
                for k in ('preparations', 'hits', 'retainedReuses', 'epochs'))
    return dict(complete=bool(valid), frames=[dict(run=run, frame=f, **r) for run, f, r in frames],
        continuousProducer=False, performanceMeasured=False)


def collect():
    configure()
    _collect()
    rows = [(p.parent.name, json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    r = read(BASE/'selected-eye-report.json')
    r['producerPrograms'] = program_evidence(rows)
    r['complete'] &= r['producerPrograms']['complete']
    write(BASE/'selected-eye-report.json', r)
    print('V291 prepared producer reuse:', r['complete'])


def deploy():
    _deploy()
    print('V291 armed: persistent producer programs with explicit generation admission; native renderer retained.')


previous.configure = configure
previous.previous.configure = configure
previous.previous.previous.configure = configure
previous.previous.previous.previous.configure = configure
previous.previous.previous.previous.previous.configure = configure
previous.previous.previous.previous.previous.prior.configure = configure
previous.previous.previous.previous.previous.prior._verify = verify_bridge
suite.configure = configure
suite.prepare = prepare
suite.test_ui = test_ui

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('tests', 'resume', 'verify', 'deploy', 'collect', 'restore'))
    action = p.parse_args().action
    configure()
    BASE.mkdir(exist_ok=True)
    if action == 'tests':
        suite.private.invoke(['cmake', '--build', INPUT/'build/vs', '--config', 'Release', '--target',
            'OCUAFWFinishedWaterTests', 'OCUAFWCompactResourceMapTests', 'OCUAFWCompactStereoInstanceTests', '--parallel', '4'], BASE/'water-build.txt')
        previous.previous.previous.proof.old.tests()
        previous.previous.previous.proof.tests()
        suite.tests()
    elif action in ('verify', 'deploy', 'collect'):
        globals()[action]()
    else:
        getattr(suite, action)()
