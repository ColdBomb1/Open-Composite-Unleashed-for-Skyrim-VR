"""V228: retain synchronized material atlases across compact consumer reads."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_shared_material_atlas as previous
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v228-material-seed-cache'
PRIOR=BASE.parent/'v227-shared-material-atlas'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.previous.engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=228;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWCompactDepthStream.h','AFWNativeCoordinateMaterials.h',
                    'AFWCompactSceneTrialTests.cpp','AFWCompactComputeChainTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V228 retain synchronized material/water/UI atlases by compact image identity and content revision; no redundant copy-back after a consumer'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/name for name in ('shared-material-atlas-report.json','menu-ui-report.json',
                                   'conditional-sss-report.json','execution-report.json','scene-job.json')]
    assert all(read(PRIOR/name)['complete'] for name in
               ('shared-material-atlas-report.json','menu-ui-report.json','conditional-sss-report.json'))
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v227-passed-evidence.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'seed-cache-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_material_seed_cache.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'seed-cache-collector-tests.json',dict(passed=True,testCases=5))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['materialSeedCacheTested']
    assert read(BASE/'seed-cache-collector-tests.json')==dict(passed=True,testCases=5)
    proof=BASE/'v227-passed-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_material_seed_cache.py'),
                 proof,BASE/'seed-cache-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V228 verified: revision-based material seed reuse, clear/copy invalidation, unchanged per-eye image acceptance.')


def accept_seed_cache(atlas):
    valid=atlas.get('complete') is True and len(atlas.get('frames',[]))==2
    rows=[];total_saved=0
    for frame in atlas.get('frames',[]):
        roles={};passed=True;copies=old_copies=actual_bytes=saved_bytes=0
        for role,entry in frame['roles'].items():
            o=entry['owner'];e=entry['expected']
            n=o.get('compactSeeds',-1);reuses=o.get('seedReuses',-1)
            amount=o.get('seedBytes',-1);saved=o.get('avoidedSeedBytes',-1)
            good=(all(type(x) is int and x>=0 for x in (n,reuses,amount,saved)) and n%2==0 and
                  n>=e['allocations']*2 and amount>=e['bytes'] and
                  o.get('seedCache')=='compact_source_identity_and_revision')
            sizes=[d['width']*d['height']*previous.PIXEL_BYTES[d['format']] for d in e['targets'].values()]
            if sizes and good:
                good &= (min(sizes)*(n//2)<=amount<=max(sizes)*(n//2) and
                         min(sizes)*reuses<=saved<=max(sizes)*reuses)
            else:good=False
            passed &= good;copies+=n;old_copies+=n+2*reuses;actual_bytes+=amount;saved_bytes+=saved
            roles[role]=dict(passed=bool(good),seedCopies=n,avoidedSeedCopies=2*reuses,
                             copiedBytes=amount,avoidedCopiedBytes=saved)
        total_saved+=saved_bytes
        rows.append(dict(run=frame['run'],frame=frame['frame'],passed=bool(passed),roles=roles,
            seedCopies=copies,previousPolicySeedCopies=old_copies,
            copiedBytes=actual_bytes,avoidedCopiedBytes=saved_bytes))
        valid &= passed
    valid &= total_saved>0
    return dict(complete=bool(valid),atlasComplete=atlas.get('complete') is True,frames=rows,
                avoidedCopiedBytes=total_saved,performanceMeasured=False,wholePipelineReady=False,
                accounting='Logical CopySubresourceRegion payload avoided by reusing unchanged sources; not a GPU timing measurement.')


def collect():
    configure();previous.collect()
    result=accept_seed_cache(read(BASE/'shared-material-atlas-report.json'))
    write(BASE/'material-seed-cache-report.json',result)
    print('V228 material seed cache complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V228 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
