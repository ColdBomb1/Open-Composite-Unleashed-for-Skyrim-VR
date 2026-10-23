"""V292: retain submission validation while capturing references only on saved frames."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_producer_programs as previous
import afw_water_color_proof as water_proof
from verify_afw_compact_boundaries import ROOT, INPUT
from afw_water_refraction_evidence import submission_observation_evidence

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v292-submission-observation'
PRIOR=BASE.parent/'v291-producer-programs'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v292-regression'
    suite.owned.capture.VERSION=292;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWFinishedPairConsumer.h','AFWFinishedUITests.cpp','AFWCompactSceneTrial.h',
        'AFWCompactManifestTests.cpp','afw_water_refraction_evidence.py'}


def prepare():
    job=_prepare();job['observeSavedSubmissionOnly']=True
    job['candidateDefinition']='V292 direct pair validation without reference allocations/copies on unsaved frames; saved-frame image evidence retained; V291 producer reuse retained; native rendering retained; no performance claim'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    with (BASE/'submission-observation-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_submission_observation.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'observeSavedSubmissionOnly'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_submission_observation.py'),
        Path(__file__).with_name('afw_water_refraction_evidence.py'),INPUT/'src/AFWFinishedPairConsumer.h',INPUT/'tests/AFWFinishedUITests.cpp']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'submission-observation-tests.txt']
    return _bridge(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        assert read(BASE/f'ui-{device}/result.json')['copylessSubmissionFrames']==256
        assert read(suite.REGRESSION/f'manifest-{device}.json')['submissionObservationPolicyTested']
    assert '\nOK\n' in (BASE/'submission-observation-tests.txt').read_text()
    _verify()


def collect():
    configure();_collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    r=read(BASE/'selected-eye-report.json');r['submissionObservation']=submission_observation_evidence(rows)
    r['complete'] &= r['submissionObservation']['complete'] and r['submissionObservation']['savedOnly']
    write(BASE/'selected-eye-report.json',r);print('V292 submission observation:',r['complete'])


def deploy():
    _deploy();print('V292 armed: ordinary pair validation uses no diagnostic copies; saved frames retain complete image evidence.')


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
        water_proof.old.tests();water_proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
