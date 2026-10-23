"""V301: issued private GPU input audit and whole-chain dependency inventory."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_shared_consumer_batch as previous
from afw_producer_dependencies import evidence
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v301-producer-reads'
PRIOR=BASE.parent/'v300-replacement'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy
CHANGED={'AFWProducerReadAudit.h','AFWProducerReadAuditTests.cpp','AFWNativeExecutionCapture.h','AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp','CMakeLists.txt'}


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v301-regression'
    suite.owned.capture.VERSION=301;suite.owned.capture.verify=verify;suite.CHANGED|=CHANGED


def prepare():
    job=_prepare();job['producerReadAudit']=True
    job['candidateDefinition']=('V301 audits actual private GPU image reads/writes at command, transfer, and frame boundaries; '
        'tracks remaining native image dependencies through copies and history; retains V300 shared cube replacement and native world rendering; '
        'no whole-pipeline GPU savings claim')
    write(BASE/'scene-job.json',job);return job


def focused():
    suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',
        'OCUAFWProducerReadAuditTests','OpenCompositeInput','OCUAFWNativeExecutionTests','--parallel','4'],BASE/'producer-read-build.txt')
    for device in ('hardware','warp'):
        suite.private.invoke([INPUT/'build/vs/Release/OCUAFWProducerReadAuditTests.exe',device,BASE/f'producer-read-{device}.json'],BASE/f'producer-read-{device}.txt')
    with (BASE/'dependency-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_producer_dependencies.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'producer-read-tested.json',dict(binarySHA256=sha(INPUT/'build/vs/Release/OCUAFWProducerReadAuditTests.exe'),passed=True))


def test_ui():
    _test_ui();focused();previous.refresh_regression()


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'producerReadAudit'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('afw_producer_dependencies.py'),Path(__file__).with_name('test_afw_producer_dependencies.py')]
    kwargs['extra_sources'] += [p for directory in ('src','tests') for p in (INPUT/directory).iterdir() if p.name in CHANGED]
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'dependency-collector-tests.txt',BASE/'producer-read-tested.json']
    kwargs['extra_assets'] += [BASE/f'producer-read-{device}.json' for device in ('hardware','warp')]
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        r=read(BASE/f'producer-read-{device}.json')
        assert r['passed'] and r['debugWarnings']==0 and r['cases']>=12 and r['pixelsUnchanged'] and r['hookedDispatchAndCopy']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['producerReadAuditPolicyTested']
    assert read(BASE/'producer-read-tested.json')['binarySHA256']==sha(INPUT/'build/vs/Release/OCUAFWProducerReadAuditTests.exe')
    assert '\nOK\n' in (BASE/'dependency-collector-tests.txt').read_text()
    assert read(BASE/'scene-job.json')['producerReadAudit'] is True
    _verify()


def collect():
    configure();_collect()
    reports=[]
    for path in sorted((BASE/'runtime').glob('*/execution.jsonl')):
        def rows():
            with path.open() as f:
                for line in f:yield json.loads(line)
        reports.append(dict(runtime=path.parent.name,**evidence(rows)))
    result=dict(complete=bool(reports) and all(r['complete'] for r in reports),runs=reports,nativeWorldSuppressed=False,performanceMeasured=False)
    write(BASE/'producer-dependency-result.json',result)
    report=read(BASE/'selected-eye-report.json');report['producerDependencies']=result;report['complete'] &= result['complete'];write(BASE/'selected-eye-report.json',report)
    print('V301 issued GPU dependency coverage:',result['complete'])
    for r in reports:print('Residual native image read groups:',len(r['residualNativeReads']),'unowned consumers:',len(r['unownedNativeConsumers']),'coverage failures:',r['failures'])


def deploy():
    _deploy();print('V301 armed: actual private GPU dependency audit across the captured frame. Native world retained; no full-pipeline performance claim.')


chain=previous
while True:
    chain.configure=configure
    if not hasattr(chain,'previous'):break
    chain=chain.previous
chain.prior.configure=configure;chain.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','focused','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        focused();previous.focused()
        owner=previous
        while not hasattr(owner,'water_proof'):owner=owner.previous
        owner.water_proof.old.tests();owner.water_proof.tests();suite.tests()
    elif action in ('focused','verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
