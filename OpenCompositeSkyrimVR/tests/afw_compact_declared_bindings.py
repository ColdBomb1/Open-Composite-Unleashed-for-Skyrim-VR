"""V164: repeat connected color capture with declaration-only bindings handled.

Same six outputs, full resolution, shader bank and menu trigger as V163.
Only the diagnostic runtime changes; no performance claim or game launch.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil

import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v164-declared-bindings'
PRIOR=color.BASE
TARGETS=color.TARGETS
read=settled.read


def prepare():
    BASE.mkdir(parents=True,exist_ok=True)
    receipt=read(PRIOR/'verification.json')
    for name in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json'):
        source=PRIOR/name
        expected=next(x['sha256'] for x in receipt['assets'] if Path(x['path'])==source)
        assert sha(source)==expected
        shutil.copyfile(source,BASE/name)
    return read(BASE/'scene-job.json')


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployment=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status']=='deployed':
        originals={x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p=Path(item['path']);old=originals.get(str(p))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(p)==deployment['candidateInputSHA256' if p.suffix=='.dll' else 'testIniSHA256']
            else:assert sha(p)==item['sha256']
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==census.ORIGINAL_CS
    sources=installed_sources()
    changed={'AFWCompactSceneInputs.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for program in job['programs']+job['comparisonPrograms']:
        for code in [program['original'],*program['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','passive','depth-chain'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):
                assert r['connectedColorSequenceTested'] and r['colorSequenceFrames']==1
                assert r['declarationOnlyBindingsTested'] and r['failedCommandEvidenceTested']
            if prefix=='passive':assert r['pixelsUnchanged']==663 and r['menuCycleTriggerTested']
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__)}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);source_files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst)
        source_files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json')]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=source_files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(sources),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))


def configure():
    mixed.BASE=BASE;census.VERSION=164;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        connectedColorTargets=TARGETS,connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V164 connected color with declaration bindings armed; no game launch.')


def collect():
    # Reuse the same reports, including explicit rejection of partial capture.
    color.BASE=BASE;color.configure=configure;color.collect()


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('prepare','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
