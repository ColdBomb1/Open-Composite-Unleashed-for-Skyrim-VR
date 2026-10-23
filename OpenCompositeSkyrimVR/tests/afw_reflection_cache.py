"""V294: reuse exact shader reflection and creation identities in the producer."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_producer_continuation as previous
from verify_afw_compact_boundaries import ROOT, INPUT

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v294-reflection-cache'
PRIOR=BASE.parent/'v293-producer-continuation'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v294-regression'
    suite.owned.capture.VERSION=294;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWCompactShaderBank.h','AFWTemporalEyeTests.cpp','AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp'}


def prepare():
    job=_prepare();job['cacheProducerReflection']=True
    job['candidateDefinition']='V294 exact-content per-thread reflection and shader identity cache; live uploads and every frame contract remain checked; four diagnostic and eight continuation frames; native rendering retained'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    with (BASE/'reflection-cache-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_reflection_cache.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'cacheProducerReflection'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_reflection_cache.py'),
        INPUT/'src/AFWCompactShaderBank.h',INPUT/'tests/AFWTemporalEyeTests.cpp']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'reflection-cache-tests.txt']
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        assert read(suite.REGRESSION/f'manifest-{device}.json')['reflectionCachePolicyTested']
        report=read(BASE/f'temporal-eye-{device}.json')
        assert report['cachedTemporalPixelsExact'] and report['reflectionCache']['passed']
        assert all(report['reflectionCache'][k] for k in ('threadIsolation','contentAndStageIdentity','capacityFallback','retainedInterfaceValid'))
    assert '\nOK\n' in (BASE/'reflection-cache-tests.txt').read_text()
    _verify()


def reflection_evidence(rows):
    frames=[r for r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    valid=len(frames)==12
    reports=[]
    for row in frames:
        r=row.get('reflectionCache',{})
        counts=[r.get(k) for k in ('entries','bytes','hits','preparations','uncached','failures','frameHits','framePreparations')]
        good=all(type(x) is int and x>=0 for x in counts)
        good &= r.get('enabled') is True and r.get('sameThread') is True and r.get('performanceMeasured') is False
        if good:
            good &= 0<r['entries']<=512 and r['bytes']<=32*1024*1024 and r['failures']==0
            good &= r['frameHits']>0 and r['preparations']>=r['entries']
        valid &= good
        reports.append(dict(frame=row.get('frame'),**r))
    if reports:
        valid &= reports[-1].get('hits',0)>reports[0].get('hits',0)
        for a,b in zip(reports,reports[1:]):
            valid &= all(type(a.get(k)) is int and type(b.get(k)) is int and a[k]<=b[k] for k in ('hits','preparations','entries','bytes','uncached'))
    return dict(complete=bool(valid),frames=reports,performanceMeasured=False)


def collect():
    configure();_collect()
    rows=[json.loads(line) for name in ('compact-scene.jsonl','producer-continuation.jsonl')
        for path in (BASE/'runtime').glob('*/'+name) for line in path.open()]
    result=read(BASE/'selected-eye-report.json');result['reflectionCache']=reflection_evidence(rows)
    result['complete'] &= result['reflectionCache']['complete']
    write(BASE/'selected-eye-report.json',result);print('V294 shader reflection cache:',result['complete'])


def deploy():
    _deploy();print('V294 armed: cached immutable shader metadata; current frame bindings, uploads and ownership remain validated.')


chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',
            'OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','OCUAFWCompactStereoInstanceTests','--parallel','4'],BASE/'water-build.txt')
        previous.previous.water_proof.old.tests();previous.previous.water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
