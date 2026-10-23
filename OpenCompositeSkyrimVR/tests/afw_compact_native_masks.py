"""V207: preserve native material write masks in the ordered-store experiment."""
import argparse
import json
from pathlib import Path
import shutil

import afw_compact_native_stores as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v207-native-masks'
PRIOR=previous.BASE
read,write=previous.read,previous.write
_configure,_tests,_verify=previous.configure,previous.tests,previous.verify
_deploy,_collect,_restore=previous.deploy,previous.collect,previous.restore


def prepare():
    BASE.mkdir(exist_ok=True)
    for name in ('known-programs.json','capture.request','overlay-manifest.json','shader-change-proof.json',
                 'v204-evidence.json','v205-raster-evidence.json','store-compiler-job.json',
                 'store-compiler-results.jsonl','store-overlay-manifest.json'):
        source=PRIOR/name;target=BASE/name
        if target.exists():assert sha(target)==sha(source),name
        else:shutil.copyfile(source,target)
    for name in ('overlay','store-overlay','store-bytecode'):
        if not (BASE/name).exists():shutil.copytree(PRIOR/name,BASE/name)
    result=read(PRIOR/'native-stores-report.json')
    comparisons=[x for x in result['comparisons'] if x['event']=='comparison']
    assert len(comparisons)==2 and all(x.get('connectedFailure')=='native_store_blend_or_mask' for x in comparisons)
    assert all(x.get('bothEyesExercised') for x in comparisons)
    assert all(x['verifiedBoundPixelSnapshots'] and not x['missing'] for x in result['materialConstants'])
    write(BASE/'v206-evidence.json',dict(comparisonFailures=[dict(ps=x['ps'],frame=x['frame'],
        failure=x['connectedFailure']) for x in comparisons],materialConstants=result['materialConstants'],
        nativeStoreExecuted=False,performanceMeasured=False,
        conclusion='The strict four-channel overwrite gate rejected both materials before the new draw. '
        'The saved capture does not record the exact blend/mask values, so do not claim which field caused it. '
        'V207 accepts format-aware and masked replacement, records every output state and still rejects destination-dependent blends.'))
    job=read(PRIOR/'scene-job.json')
    job['candidateDefinition']='V207 native-coordinate ordered stores with exact native channel write masks; private native depth reference'
    write(BASE/'scene-job.json',job)
    return job


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR
    previous.prepare=prepare;previous.configure=configure;previous.verify=verify
    previous.CHANGED={'AFWCompactNativeStore.h','AFWCompactSceneTrial.h','AFWCompactNativeStoreTests.cpp','afw_compact_native_stores.py'}
    _configure()
    previous.trace.census.VERSION=207


def tests():
    configure();_tests()


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        r=read(BASE/f'native-stores-{device}.json')
        assert r['mixedOutputFormats']==7 and r['writeMaskCases']==4 and r['destinationBlendRejected']
    r=read(BASE/'verification.json')
    for p in (Path(__file__),):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    p=BASE/'v206-evidence.json';r['assets'].append(dict(path=str(p),sha256=sha(p)))
    write(BASE/'verification.json',r)
    print('V207 verified: seven formats, partial masks and state restoration; unchanged material shaders.')


def deploy():
    configure();_deploy()
    print('V207 armed; no game launch.')


def collect():
    configure();_collect()


def restore():
    configure();_restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
