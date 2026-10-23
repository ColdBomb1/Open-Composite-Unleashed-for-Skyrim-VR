"""V290: retain producer storage leases throughout all rendering histories."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_producer_storage as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v290-history-storage'
# V289 stopped at alpha history import. Its incomplete run is not a reference.
PRIOR = BASE.parent/'v288-water-color-disparity'
suite = previous.suite
read, write = previous.read, previous.write
_configure, _prepare, _test_ui = previous.configure, previous.prepare, previous.test_ui
_verify, _bridge, _collect, _deploy = previous.verify, previous.verify_bridge, previous.collect, previous.deploy
HISTORIES = {'alpha': 1, 'exposure': 1, 'volumetric': 2, 'water': 1}


def configure():
    previous.BASE = BASE
    previous.PRIOR = PRIOR
    _configure()
    suite.REGRESSION = BASE.parent/'v290-regression'
    suite.owned.capture.VERSION = 290
    suite.owned.capture.verify = verify
    suite.CHANGED |= {'AFWCompactTextureStorage.h', 'AFWCompactResourceMap.h', 'AFWCompactDepthStream.h',
        'AFWCompactAlphaHistory.h', 'AFWCompactExposureHistory.h', 'AFWCompactVolumetricHistory.h',
        'AFWCompactWaterHistory.h', 'AFWTemporalEyeTests.cpp'}


def prepare():
    job = _prepare()
    job['candidateDefinition'] = ('V290 producer texture reuse with leases for alpha, exposure, volumetric light/depth, '
        'and water histories; V288 water/player/UI retained; native renderer retained; no performance claim')
    write(BASE/'scene-job.json', job)
    return job


def test_ui():
    _test_ui()
    with (BASE/'history-storage-tests.txt').open('w') as log:
        subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', str(Path(__file__).parent),
            '-p', 'test_afw_history_storage.py'], check=True, stdout=log, stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_sources'] = list(kwargs.get('extra_sources', ())) + [Path(__file__),
        Path(__file__).with_name('test_afw_history_storage.py'), INPUT/'tests/AFWTemporalEyeTests.cpp']
    kwargs['extra_sources'] += [INPUT/'src'/f'AFWCompact{name}History.h'
        for name in ('Alpha', 'Exposure', 'Volumetric', 'Water')]
    kwargs['extra_assets'] = list(kwargs.get('extra_assets', ())) + [BASE/'history-storage-tests.txt']
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware', 'warp'):
        report = read(BASE/f'temporal-eye-{device}.json')
        r = report['pooledHistories']
        assert report['passed'] and report['debugWarnings'] == 0
        assert r['passed'] and r['frames'] == 128 and r['streamFrames'] == 64
        assert r['unleasedSelfImportReproduced'] and r['allTemporalPixelsExact'] and r['leasesReleasedOnReset']
        assert 0 < r['steadyAllocations'] <= 12
    assert '\nOK\n' in (BASE/'history-storage-tests.txt').read_text()
    _verify()


def history_evidence(rows):
    rows = list(rows)
    headers = [r for _, r in rows if r.get('event') == 'header']
    ends = [(run, r['frame']) for run, r in rows if r.get('event') == 'frame_end' and r.get('colorFrame')]
    keys = set(ends)
    valid = bool(headers) and all(r.get('reusableProducerStorage') is True for r in headers)
    valid &= len(ends) == len(keys) == 4
    frames = []
    for kind, expected in HISTORIES.items():
        commits = [(run, r) for run, r in rows if r.get('event') == f'{kind}_history_commit']
        valid &= len(commits) == 4 and {(run, r.get('frame')) for run, r in commits} == keys
        for run, r in commits:
            h = r.get('history', {})
            ok = r.get('success') is True and h.get('committed') is True
            ok &= h.get('frame') == r.get('frame') and h.get('storageLeases') == expected
            valid &= ok
            frames.append(dict(run=run, frame=r.get('frame'), history=kind,
                storageLeases=h.get('storageLeases'), complete=bool(ok)))
    return dict(complete=bool(valid), commits=frames, continuousProducer=False, performanceMeasured=False)


def collect():
    configure()
    _collect()
    rows = [(p.parent.name, json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    r = read(BASE/'selected-eye-report.json')
    r['historyStorage'] = history_evidence(rows)
    r['complete'] &= r['historyStorage']['complete']
    write(BASE/'selected-eye-report.json', r)
    print('V290 retained rendering histories:', r['complete'])


def deploy():
    _deploy()
    print('V290 armed: all rendering histories retain producer pool leases; four diagnostic WORLD frames, native renderer retained.')


previous.configure = configure
previous.previous.configure = configure
previous.previous.previous.configure = configure
previous.previous.previous.previous.configure = configure
previous.previous.previous.previous.prior.configure = configure
previous.previous.previous.previous.prior._verify = verify_bridge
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
            'OCUAFWFinishedWaterTests', 'OCUAFWCompactResourceMapTests', '--parallel', '4'], BASE/'water-build.txt')
        previous.previous.proof.old.tests()
        previous.previous.proof.tests()
        suite.tests()
    elif action in ('verify', 'deploy', 'collect'):
        globals()[action]()
    else:
        getattr(suite, action)()
