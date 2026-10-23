"""V162: repeat V161 after a deliberate in-world menu cycle, not during load.

The trigger is diagnostic only; no production delay, shader change, or GPU
performance claim. Keep the user's native scene while comparing private draws.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil

import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v162-settled-capture'
PRIOR = BASE.parent/'v161-shadow-coordinates'
TRIGGER = 'world-menu-cycle-v1'
REQUEST = 'native-allocation-ownership-v2\n'+TRIGGER+'\n'


def read(path):
    return json.loads(Path(path).read_text())


def prepare():
    BASE.mkdir(parents=True, exist_ok=True)
    prior = read(PRIOR/'verification.json')
    expected = next(x['sha256'] for x in prior['assets'] if Path(x['path']) == PRIOR/'scene-job.json')
    assert sha(PRIOR/'scene-job.json') == expected == prior['jobSHA256']
    for name in ('scene-job.json', 'known-programs.json'):
        shutil.copyfile(PRIOR/name, BASE/name)
    job=read(BASE/'scene-job.json');job['comparisonPhase']=3
    census.write(BASE/'scene-job.json',job)
    (BASE/'capture.request').write_text(REQUEST, encoding='ascii')
    return read(BASE/'scene-job.json')


def verify():
    job = prepare()
    prior = read(PRIOR/'verification.json')
    deployment = read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status'] == 'deployed':
        originals = {x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p = Path(item['path'])
            if str(p) in originals:
                old = originals[str(p)]
                assert sha(Path(old['backup'])) == old['sha256'] == item['sha256']
                expected = deployment['candidateInputSHA256'] if p.suffix == '.dll' else deployment['testIniSHA256']
                assert sha(p) == expected
            else:
                assert sha(p) == item['sha256']
        assert not (GAME/'Data/SKSE/Plugins/AFWTargetDomainAudit.dll').exists()
    else:
        baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == census.ORIGINAL_CS
    installed = installed_sources()
    # Rendering and comparison kernels are unchanged. Only capture admission
    # changed; execute the real capture regression again on both adapters.
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in ('AFWNativeExecutionCapture.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'):
            assert sha(Path(item['path'])) == item['sha256'], item['path']
    reused = []
    for item in prior['assets']:
        assert sha(Path(item['path'])) == item['sha256'], item['path']
        reused.append(item)
    for program in job['programs']+job['comparisonPrograms']:
        for code in [program['original'],*program['cameras']]:
            assert sha(Path(code['path']))==code['sha256'],code['path']
    for device in ('hardware', 'warp'):
        report = read(BASE/f'passive-{device}.json')
        assert report['passed'] and report['debugWarnings'] == 0 and report['pixelsUnchanged'] == 663
        assert report['menuCycleTriggerTested'] and report['noImageProbeBeforeTrigger']
        for prefix in ('scene','scene-r32'):
            r=read(BASE/f'{prefix}-{device}.json')
            assert r['passed'] and r['debugWarnings']==0 and r['comparisonPhaseTested'] and r['shaderVariantComparisonTested']
    paths = {Path(x['path']) for x in prior['sourceFiles']}
    paths.update((Path(__file__), Path(__file__).with_name('test_afw_compact_settled_capture.py'),
                  INPUT/'tests/AFWNativeExecutionTests.cpp'))
    snapshots = BASE/'source-snapshots';snapshots.mkdir(exist_ok=True)
    sources = []
    for p in sorted(paths):
        dst = snapshots/p.name;shutil.copyfile(p, dst)
        sources.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = [BASE/name for name in ('scene-job.json', 'capture.request', 'known-programs.json',
                                    'passive-hardware.json', 'passive-warp.json')]
    assets += [BASE/f'{prefix}-{device}.json' for prefix in ('scene','scene-r32') for device in ('hardware','warp')]
    census.write(BASE/'verification.json', dict(passed=True, verified=datetime.now().isoformat(),
        baseline=prior['baseline'], sourceFiles=sources, assets=[dict(path=str(p),sha256=sha(p)) for p in assets],
        unchangedRenderingAssets=reused, installedSourcesUnchanged=len(installed),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'), cases=len(job['cases']), captureTrigger=TRIGGER,
        wholePipelineReady=False, performanceMeasured=False))


def configure():
    mixed.BASE=BASE;census.VERSION=162;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy()
    path=BASE/'deployment.json';receipt=read(path)
    receipt['created'].append(str(mixed.MARKER))
    receipt.update(offscreenCompactScene=True, shaderVariantComparison=True, captureTrigger=TRIGGER,
                   connectedFrame=False, performanceMeasured=False)
    census.write(path, receipt)
    shutil.copyfile(BASE/'scene-job.json', mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    assert sha(GAME/'NativePipelineCapture.request')==sha(BASE/'capture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    print('V162 armed. Load and let the scene settle; open the in-game menu, then close it. No game launch.')


def analyze_trigger(rows):
    header=next(r for r in rows if r['event']=='header')
    assert header.get('captureTrigger')==TRIGGER, 'missing explicit trigger'
    state=0;frames=[];probes=[];transitions=[]
    for row in rows:
        event=row['event']
        if event=='capture_trigger':
            new=row['state'];phase=row['phase']
            assert (new==0 and phase in (0,1,2)) or (new==1 and state==0 and phase==3) or \
                   (new==2 and state==1 and phase==4) or (new==3 and state==2 and phase==3), 'invalid trigger transition'
            state=new;transitions.append(row)
        elif event in ('frame_begin','visible_capture_ready'):
            assert (row['phase']==3 and state==3) or (row['phase']==4 and state>=2), 'capture before deliberate trigger'
            (frames if event=='frame_begin' else probes).append(row)
    summary=next((r for r in reversed(rows) if r['event']=='summary'), {})
    counts={phase:sum(r['phase']==phase for r in frames) for phase in (3,4)}
    return dict(passed=counts=={3:2,4:2} and summary.get('reason')=='complete' and summary.get('failed') is False,
                transitions=transitions, frames=frames, probes=probes,
                scope='operator-triggered after load; does not measure a game fade scalar')


def collect():
    mixed.BASE=BASE;mixed.configure=configure;mixed.collect()
    audits=[]
    for path in (BASE/'runtime').glob('*/execution.jsonl'):
        rows=[json.loads(line) for line in path.read_text().splitlines()]
        audits.append(dict(path=str(path), **analyze_trigger(rows)))
    census.write(BASE/'capture-trigger-report.json',dict(passed=bool(audits) and all(a['passed'] for a in audits),runs=audits))
    path=BASE/'scene-report.json';report=read(path)
    assert all(r['phase']==3 for r in report['comparisons']), 'non-world comparison consumed sample'
    report.update(comparisonMode='shader_variants_same_compact_depth',
                  reference='results: original compact shaders; connectedResults: V161 corrected shadow coordinates',
                  captureTrigger=TRIGGER)
    census.write(path,report)


def restore():
    configure();census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
