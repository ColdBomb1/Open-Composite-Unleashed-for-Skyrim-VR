"""V233: one immutable depth snapshot per shared native-address atlas."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_owned_depth_atlas as previous
from afw_menu_ui import engine_module
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v233-shared-depth-snapshots'
PRIOR=BASE.parent/'v232-owned-depth-atlas'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=233;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeDepthInputs.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V233 shared depth snapshot storage and physical copies; unchanged snapshot timing and explicit private source validation'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('owned-depth-atlas-report.json','material-export-boundaries-report.json',
        'shared-material-atlas-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:3])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v232-depth-evidence.json',dict(complete=True,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'depth-snapshot-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_shared_depth_snapshots.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'depth-snapshot-collector-tests.json',dict(passed=True,testCases=8))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['sharedDepthSnapshotsTested']
    assert read(BASE/'depth-snapshot-collector-tests.json')==dict(passed=True,testCases=8)
    proof=BASE/'v232-depth-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_shared_depth_snapshots.py'),
                 proof,BASE/'depth-snapshot-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V233 verified: shared snapshot copies, exact immutable snapshot contents, private sources and fixed layout.')


def accept_snapshots(atlas,depth_complete,events):
    expected={(f['run'],f['frame']):f for f in atlas.get('frames',[])}
    found={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if key not in expected or r.get('event')!='native_coordinate_depth_end':continue
        duplicate |= key in found;found[key]=r['report'].get('materialDepthInputs',{})
    valid=atlas.get('complete') is True and depth_complete and len(expected)==2 and set(found)==set(expected) and not duplicate
    result=[]
    for key,frame in expected.items():
        r=found.get(key,{})
        target=next(iter(frame['roles']['material']['expected']['targets'].values()))
        size=target['width']*target['height']*4
        allocated=r.get('allocatedSnapshots',-1);shared=r.get('sharedSnapshots',-1)
        images=r.get('physicalImages',-1);copies=r.get('textureCopies',-1)
        allocations=r.get('allocationBytes',-1);copied=r.get('copiedBytes',-1)
        writes=r.get('copyEvents',-1)+r.get('rootRefreshes',-1)
        passed=(all(type(n) is int and n>=0 for n in (allocated,shared,images,copies,allocations,copied,writes)) and
            r.get('failure')=='' and r.get('nativeDepthImports')==0 and r.get('pendingCopies')==0 and
            0<allocated<=r.get('snapshots',0) and allocated==shared==images and
            copies==writes>0 and allocations==size*images and copied==size*copies)
        valid &= passed
        result.append(dict(run=key[0],frame=key[1],passed=bool(passed),snapshots=allocated,
            physicalImages=images,allocationBytes=allocations,textureCopies=copies,logicalCopiedBytes=copied,
            pairedPolicyImages=allocated*2,pairedPolicyCopies=writes*2))
    return dict(complete=bool(valid),frames=result,wholePipelineReady=False,performanceMeasured=False,
        accounting='Private immutable depth snapshot allocations and logical copy payloads only; not GPU timing.')


def collect():
    configure();previous.collect()
    result=accept_snapshots(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'owned-depth-atlas-report.json')['complete'],previous.events(BASE))
    write(BASE/'shared-depth-snapshots-report.json',result)
    print('V233 shared depth snapshots complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V233 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
