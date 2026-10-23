"""V226: retain owned raster color when native deferred lighting omits SSS."""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys

import afw_menu_ui as previous
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v226-conditional-sss'
PRIOR=BASE.parent/'v225-menu-ui'
WORLD=BASE.parent/'v224-connected-ui'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE
    # V225 has an incomplete runtime capture. Keep the last completed world
    # evidence for legacy qualification, while comparing source/job to V225.
    previous.PRIOR=WORLD
    previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=226;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWCompactConnectedCompute.h','AFWCompactComputeChainTests.cpp','AFWCompactSceneTrial.h'}


def expected_compute(folder):
    names={p['original']['sha256']:p['connectedCompute'] for p in read(folder/'scene-job.json')['programs']
           if p.get('connectedCompute')}
    expected={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        states={}
        for line in file.open():
            r=json.loads(line);key=(file.parent.name,r.get('frame'))
            if r['event']=='state':states[r['id']]=r
            if r['event']=='frame_begin' and r.get('phase')==4:expected[key]=Counter()
            if r['event']=='command' and key in expected:
                name=names.get((states[r['state']].get('cs') or {}).get('sha256'))
                if name:expected[key][name]+=1
    return expected


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V226 visible-menu owned pipeline with conditional SSS and retained raster MAIN'
    write(BASE/'scene-job.json',job)
    frozen=[PRIOR/'menu-ui-report.json',PRIOR/'execution-report.json',PRIOR/'scene-job.json']
    frozen+=list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    frozen+=list((PRIOR/'runtime').glob('*/execution.jsonl'))
    write(BASE/'v225-failure-evidence.json',dict(
        files=[dict(path=str(p),sha256=sha(p)) for p in frozen],
        originalCompute=[dict(run=k[0],frame=k[1],counts=dict(v)) for k,v in expected_compute(PRIOR).items()],
        captureComplete=False,reason='trial_native_water_mask_prepare_failed',
        firstDependencyFailure='compute_sss_copy_missing'))
    return job


def tests():
    configure();_tests()
    with (BASE/'conditional-sss-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_conditional_sss.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'conditional-sss-collector-tests.json',dict(passed=True,testCases=8))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        r=read(BASE/f'compute-chain-{device}.json')
        assert r['conditionalSSSTested'] and r['conditionalSSSNegativeCases']==4 and len(r['noSSSCases'])==1
        row=r['noSSSCases'][0]
        assert row['mainInputOrigin']=='owned_raster' and row['nativeSeedTargets']==[7]
        assert len(row['results'])==6 and all(x['comparison']['changedBytes']==0 for x in row['results'])
    assert read(BASE/'conditional-sss-collector-tests.json')==dict(passed=True,testCases=8)
    result=read(BASE/'verification.json')
    proof=BASE/'v225-failure-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    for path in (Path(__file__),Path(__file__).with_name('test_afw_conditional_sss.py'),
                 proof,BASE/'conditional-sss-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V226 verified: conditional SSS, exact poisoned-source controls, unchanged visible-menu acceptance.')


def accept_compute(expected,events):
    groups={key:[] for key in expected}
    for run,r in events:
        key=(run,r.get('frame'))
        if key in groups and r.get('event')=='connected_compute':groups[key].append(r)
    valid=len(expected)==2;rows=[]
    for key,counts in expected.items():
        seen=groups[key];actual=Counter(r.get('kernel') for r in seen)
        passed=bool(counts) and actual==counts and all(r.get('success') is True for r in seen)
        deferred=[r for r in seen if r.get('kernel')=='deferred_composite']
        passed &= len(deferred)==1
        for r in deferred:
            origin='burley_sss' if counts.get('burley_sss') else 'owned_raster'
            results=r.get('results',[])
            # Preserve the prior numerical raster/compute comparisons as data.
            # The mask is exact; MAIN and motion retain their existing measured
            # shader arithmetic residuals rather than claiming raw equality.
            masks=[x for x in results if x.get('output')==1]
            passed &= (r.get('mainInputOrigin')==origin and 1 not in r.get('nativeSeedTargets',[]) and
                       len(results)==6 and all(x.get('available') is True for x in results) and
                       len(masks)==2 and {x.get('eye') for x in masks}=={0,1} and
                       all(x.get('comparison',{}).get('changedBytes')==0 for x in masks) and
                       r.get('motionCoverageComplete') is True)
        valid &= passed
        rows.append(dict(run=key[0],frame=key[1],passed=bool(passed),expected=dict(counts),actual=dict(actual),events=seen))
    return dict(complete=bool(valid),frames=rows,performanceMeasured=False,wholePipelineReady=False)


def collect():
    configure();previous.collect()
    events=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend((file.parent.name,json.loads(line)) for line in file.open())
    result=accept_compute(expected_compute(BASE),events)
    result['menuComplete']=read(BASE/'menu-ui-report.json')['complete']
    result['complete'] &= result['menuComplete']
    write(BASE/'conditional-sss-report.json',result)
    print('V226 menu and conditional compute complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V226 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
