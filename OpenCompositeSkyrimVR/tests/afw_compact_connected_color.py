"""V163: retain six compact scene buffers from native clears to first consumer.

One bounded world frame, same operator trigger and same full-resolution shader
assets as V162. External inputs may still be native seeds. Not a complete color
pipeline, post-processing integration, or performance measurement.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil

import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v163-connected-color'
PRIOR=BASE.parent/'v162-settled-capture'
TARGETS=[68,69,70,71,72,73]
read=settled.read


def producer_coverage(rows,job):
    states={r['id']:r for r in rows if r['event']=='state'}
    slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['phase']==3)
    ids={s['target']:s['resource'] for s in slots if s['kind']==0}
    frame=next(r['frame'] for r in rows if r['event']=='frame_begin' and r['phase']==3)
    programs={p['original']['sha256'] for p in job['programs']}
    report=[]
    for target in TARGETS:
        rid=ids[target];clears=[];writes=[];reads=[];unknown=set()
        for r in rows:
            if r.get('frame')!=frame:continue
            if r['event']=='resource_operation' and r['operation']=='ClearRenderTargetView' and (r.get('view') or {}).get('resource')==rid:
                clears.append(r['order'])
            if r['event']!='command':continue
            s=states[r['state']]
            if rid in [o['resource'] for o in s.get('outputs',[]) if o]:
                writes.append(r['order'])
                for stage in ('vs','ps'):
                    code=(s.get(stage) or {}).get('sha256')
                    if code and code not in programs:unknown.add(code)
            if any((b.get('view') or {}).get('resource')==rid and b['type'] in (1,2,5,7)
                   for stage in ('vs','ps','cs') for b in (s.get(stage) or {}).get('bindings',[])):
                reads.append(r['order'])
        assert clears and writes and min(clears)<min(writes) and (not reads or max(writes)<min(reads)) and not unknown, target
        report.append(dict(target=target,boundDraws=len(writes),firstClear=min(clears),firstDraw=min(writes),
                           lastDraw=max(writes),firstRead=min(reads) if reads else None,unknownPrograms=sorted(unknown)))
    return dict(frame=frame,targets=report,scope='observed bindings/order; actual write effects checked by live stream')


def prepare():
    BASE.mkdir(parents=True,exist_ok=True)
    receipt=read(PRIOR/'verification.json')
    for name in ('scene-job.json','known-programs.json','capture.request'):
        p=PRIOR/name;expected=next(x['sha256'] for x in receipt['assets'] if Path(x['path'])==p)
        assert sha(p)==expected;shutil.copyfile(p,BASE/name)
    job=read(BASE/'scene-job.json');job['connectedColorTargets']=TARGETS
    census.write(BASE/'scene-job.json',job)
    capture=next((PRIOR/'runtime').glob('*/execution.jsonl'))
    rows=[json.loads(s) for s in capture.open()]
    coverage=producer_coverage(rows,job);coverage.update(capture=str(capture),captureSHA256=sha(capture))
    census.write(BASE/'producer-coverage.json',coverage)
    return job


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
    changed={'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    for item in prior['assets']+prior['unchangedRenderingAssets']:
        assert sha(Path(item['path']))==item['sha256']
    for program in job['programs']+job['comparisonPrograms']:
        for code in [program['original'],*program['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','passive','depth-chain'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['connectedColorSequenceTested'] and r['colorSequenceFrames']==1
            if prefix=='passive':assert r['pixelsUnchanged']==663 and r['menuCycleTriggerTested']
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),Path(__file__).with_name('test_afw_compact_connected_color.py')}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);source_files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);source_files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json')]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=source_files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],
        reusedAssets=prior['assets']+prior['unchangedRenderingAssets'],installedSourcesUnchanged=len(sources),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))


def configure():
    mixed.BASE=BASE;census.VERSION=163;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        connectedColorTargets=TARGETS,connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V163 connected scene color armed; no game launch.')


def collect():
    mixed.BASE=BASE;mixed.configure=configure;mixed.collect();audits=[];sequences=[]
    for p in (BASE/'runtime').glob('*/execution.jsonl'):
        audits.append(dict(path=str(p),**settled.analyze_trigger([json.loads(s) for s in p.open()])))
        for line in (p.parent/'compact-scene.jsonl').open():
            r=json.loads(line)
            if r['event']=='color_sequence':sequences.append(r)
    census.write(BASE/'capture-trigger-report.json',dict(passed=bool(audits) and all(a['passed'] for a in audits),runs=audits))
    census.write(BASE/'color-sequence-report.json',dict(sequences=sequences,
        allTargetsHaveProvenance=bool(sequences) and all(len(s['results'])==len(TARGETS)*2 and all(r['available'] for r in s['results']) for s in sequences),
        wholePipelineReady=False,performanceMeasured=False))


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('prepare','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
