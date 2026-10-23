"""V225: exercise the same owned rendering pipeline with a visible menu."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import subprocess
import sys

import afw_connected_ui as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v225-menu-ui'
PRIOR=BASE.parent/'v224-connected-ui'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def engine_module():
    owner=previous
    while not hasattr(owner,'engine'):
        owner=owner.previous
    return owner.engine


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=225;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'connectedColorPhase','comparisonPhase'}
    engine.CHANGED={'AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare()
    names=('connected-ui-report.json','connected-shadow-input-report.json','native-water-mask-report.json',
           'native-water-raster-report.json','geometry-depth-owner-report.json')
    evidence=[]
    for name in names:
        path=PRIOR/name
        assert read(path)['complete']
        evidence.append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'v224-evidence.json',dict(complete=True,reports=evidence))
    job.update(connectedColorPhase=4,comparisonPhase=4,
        candidateDefinition='V225 visible-menu correctness with the same independent depth, UI and compact postprocessing pipeline')
    write(BASE/'scene-job.json',job)
    return job


def tests():
    configure();_tests()
    with (BASE/'menu-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_menu_ui.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'menu-collector-tests.json',dict(passed=True,testCases=13))


def verify():
    configure();_verify()
    job=read(BASE/'scene-job.json')
    assert job['connectedColorPhase']==job['comparisonPhase']==4 and job['connectedUI']
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['connectedColorPhaseTested']
        assert read(BASE/f'manifest-{device}.json')['connectedColorPhasePolicyTested']
    assert read(BASE/'menu-collector-tests.json')==dict(passed=True,testCases=13)
    result=read(BASE/'verification.json')
    for item in read(BASE/'v224-evidence.json')['reports']:
        assert sha(Path(item['path']))==item['sha256']
    for path in (Path(__file__),Path(__file__).with_name('test_afw_menu_ui.py'),
                 BASE/'v224-evidence.json',BASE/'menu-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V225 verified: bounded menu capture, visible per-eye UI acceptance, unchanged world pipeline.')


def expected_menu(folder):
    # Decode the original stream, not the success-filtered compact reports.
    contracts=dict(re.findall(r'\{"([a-z_]+)","([a-f0-9]{64})"',
                             (INPUT/'src/AFWCompactPostContracts.h').read_text()))
    post_names={code:name for name,code in contracts.items()}
    expected={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        states={};roots={}
        for line in file.open():
            r=json.loads(line);k=(file.parent.name,r.get('frame'));e=r.get('event')
            if e=='state':states[r['id']]=r
            if e=='frame_begin' and r.get('phase')==4:
                assert k not in expected,('duplicate native menu',k)
                expected[k]=dict(producers=0,readers=0,unknownWriters=0,posts={})
            if e=='native_targets':roots[k]={(s['kind'],s['target']):s['resource'] for s in r['slots']}
            if e!='command' or k not in expected:continue
            s=states[r['state']];target=roots[k][0,14];row=expected[k]
            if any(v and v.get('resource')==target for v in s.get('outputs',[])):
                row['producers']+=1
                valid=(r.get('kind') in (2,3) and
                       (s.get('vs') or {}).get('sha256')==previous.UI_VS and
                       (s.get('ps') or {}).get('sha256')==previous.UI_PS and
                       (s.get('depth') or {}).get('resource')==roots[k][1,0])
                if not valid:row['unknownWriters']+=1
            if any((v.get('view') or {}).get('resource')==target for stage in ('vs','ps','cs')
                   for v in (s.get(stage) or {}).get('bindings',[])):
                row['readers']+=1
            post=post_names.get((s.get('ps') or {}).get('sha256'))
            if post:row['posts'][post]=row['posts'].get(post,0)+1
    return expected


def exact_eyes(row):
    results=row.get('results',[])
    return (row.get('readbackBudgetAvailable') is True and len(results)==2 and
            {r.get('eye') for r in results}=={0,1} and
            all(r.get('comparison',{}).get('available') is True and
                r['comparison'].get('changedBytes')==0 for r in results))


def accept_menu(expected,events,capture_complete,world_evidence_complete):
    groups={name:{} for name in ('owned_ui_end','native_coordinate_depth_end','owned_depth_consumers_end',
                                'depth_stream_end','frame_end')}
    duplicates=[]
    for run,r in events:
        name=r.get('event');key=(run,r.get('frame'))
        if name not in groups or key not in expected:continue
        if key in groups[name]:duplicates.append(dict(event=name,run=run,frame=key[1]))
        groups[name][key]=r
    valid=(capture_complete and world_evidence_complete and len(expected)==2 and not duplicates and
           all(set(values)==set(expected) for values in groups.values()))
    rows=[]
    for key,e in sorted(expected.items()):
        ui=groups['owned_ui_end'].get(key,{})
        depth=groups['native_coordinate_depth_end'].get(key,{})
        consumers=groups['owned_depth_consumers_end'].get(key,{})
        stream=groups['depth_stream_end'].get(key,{}).get('report',{})
        end=groups['frame_end'].get(key,{})
        producer=ui.get('owner',{});d=depth.get('report',{})
        posts=stream.get('postEvents',[])
        actual_posts=dict(Counter(p.get('pass') for p in posts))
        seeds=[b.get('input',{}) for image in stream.get('nativeSeedAudit',{}).get('images',[])
               for b in image.get('bindings',[])]
        visible=all(r.get('comparison',{}).get('nativeContent',{}).get('visible') is True and
                    r['comparison']['nativeContent'].get('litPixels',0)>0 for r in ui.get('results',[]))
        passed=(e.get('unknownWriters')==0 and
            ui.get('phase')==end.get('phase')==end.get('colorPhase')==4 and end.get('colorFrame') is True and
            ui.get('producerDraws')==ui.get('depthDraws')==producer.get('draws')==e['producers']>0 and
            ui.get('consumerReads')==e['readers']>0 and exact_eyes(ui) and visible and
            producer.get('failure')=='' and producer.get('nativeColorSeeds')==ui.get('nativeColorSeeds')==0 and
            not any(s.get('kind')==0 and s.get('target')==14 for s in seeds) and
            exact_eyes(depth) and exact_eyes(consumers) and d.get('ready') is True and d.get('failure')=='' and
            d.get('nativeDepthImports')==0 and stream.get('ownedMainDepth') is True and
            stream.get('mainValid') is True and stream.get('ownedDepthFailed') is False and
            stream.get('failures')=={} and stream.get('auxiliaryColorCount')==4 and
            stream.get('fullscreenDraws')==sum(e['posts'].values())>0 and actual_posts==e['posts'] and
            e['posts'].get('ui_composite')==1 and all(p.get('success') is True for p in posts))
        valid &= passed
        rows.append(dict(run=key[0],frame=key[1],passed=bool(passed),expected=e,ui=ui,
                         depth=depth,consumers=consumers,stream=stream,remainingNativeInputs=seeds))
    # Temporal bootstrapping is allowed only on the first captured menu frame.
    if rows:valid &= not rows[-1]['remainingNativeInputs']
    return dict(complete=bool(valid),frames=rows,duplicateEvents=duplicates,
                captureComplete=bool(capture_complete),priorWorldComplete=bool(world_evidence_complete),
                visibleUIRequired=True,performanceMeasured=False,wholePipelineReady=False)


def collect():
    configure()
    # Reuse immutable raw capture validation. Earlier world-specific collectors
    # are intentionally not repurposed as menu validators.
    engine_module().trace.census.collect()
    capture=read(BASE/'execution-report.json')
    capture_complete=(len(capture['runs'])==1 and all(r['sampledPhasesComplete'] for r in capture['runs']))
    prior_complete=read(BASE/'v224-evidence.json')['complete']
    for item in read(BASE/'v224-evidence.json')['reports']:
        prior_complete &= sha(Path(item['path']))==item['sha256'] and read(Path(item['path']))['complete']
    events=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend((file.parent.name,json.loads(line)) for line in file.open())
    result=accept_menu(expected_menu(BASE),events,capture_complete,prior_complete)
    write(BASE/'menu-ui-report.json',result)
    print('V225 visible-menu pipeline complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V225 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
