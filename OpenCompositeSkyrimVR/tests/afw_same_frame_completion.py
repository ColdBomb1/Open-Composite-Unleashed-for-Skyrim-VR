"""V275: finish the private pair at native final-UI return, in its own frame."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_finished_pair as prior
from verify_afw_compact_boundaries import ROOT, INPUT

suite=prior.suite
BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v275-same-frame-completion'
PRIOR=BASE.parent/'v274-finished-pair'
read,write=prior.read,prior.write
_configure=prior.configure
_test_ui=prior.test_ui
_verify=prior._verify


def configure():
    prior.BASE=BASE;prior.PRIOR=PRIOR
    _configure();suite.REGRESSION=BASE.parent/'v275-regression'
    suite.CHANGED |= {'Main.cpp','AFWCompactSceneTrial.h','AFWNativeExecutionCapture.h','AFWNativeExecutionTests.cpp','AFWCompactManifestTests.cpp'}
    suite.owned.capture.VERSION=275;suite.owned.capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'selected-eye-report.json')['complete']
    job=read(PRIOR/'scene-job.json');job.update(finishAtUIReturn=True,
        finishedPlayerPrograms=read(BASE/'shaders/programs.json'),finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        candidateDefinition='V275 same-native-frame private pair completion at final UI return, with late-write validation; no XR submission')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def test_ui():
    _test_ui()
    with (BASE/'same-frame-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_same_frame_completion.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'finishAtUIReturn'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[
        Path(__file__),Path(__file__).with_name('test_afw_same_frame_completion.py'),INPUT/'src/AFWFinishedBoundary.h']
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'same-frame-tests.txt']
    return _verify(**kwargs)


def verify():
    configure()
    for device in ('hardware','warp'):
        assert read(suite.REGRESSION/f'manifest-{device}.json')['finishedBoundaryPolicyTested']
        assert read(suite.REGRESSION/f'execution-{device}.json')['terminalCompletionStateTested']
    assert '\nOK\n' in (BASE/'same-frame-tests.txt').read_text()
    prior.verify()


def completion_evidence(rows,execution):
    ends={r['frame']:r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')}
    tails=[r for _,r in rows if r.get('event')=='finished_boundary_tail']
    calls=[r for r in execution if r.get('event')=='finished_boundary']
    valid=len(ends)==len(tails)==len(calls)==4
    valid &= {r.get('frame') for r in tails}==set(ends)=={r.get('frame') for r in calls}
    valid &= all(r.get('completionBoundary')=='final_ui_return' for r in ends.values())
    valid &= all(r.get('complete') is True and r.get('writes')==0 and r.get('commands',-1)>=0 and r.get('operations',-1)>=0 for r in tails)
    valid &= all(r.get('sameNativeFrame') is True and r.get('before') is False and
        r.get('stage')=='ISCopyDynamicFetchDisabled' and r.get('phase')==3 for r in calls)
    safe=lambda s:s.get('tracked') is True and s.get('entriesKnown') is True and s.get('activeQueries')==0 and s.get('failed') is False and s.get('uncertain') is False
    valid &= all(safe(r.get('queryState',{})) and r.get('predicated') is False for r in calls)
    return dict(complete=bool(valid),completedFrames=sorted(ends),lateWrites=sum(r.get('writes',0) for r in tails),
        tailCommands=sum(r.get('commands',0) for r in tails),tailOperations=sum(r.get('operations',0) for r in tails))


def collect():
    configure();prior.collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    execution=[json.loads(line) for p in (BASE/'runtime').glob('*/execution.jsonl') for line in p.open()]
    result=read(BASE/'selected-eye-report.json');result['sameFrameCompletion']=completion_evidence(rows,execution)
    result['complete'] &= result['sameFrameCompletion']['complete']
    write(BASE/'selected-eye-report.json',result);print('V275 same-frame completion:',result['complete'])


prior.configure=configure;prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'))
    action=p.parse_args().action
    if action in ('verify','collect'):globals()[action]()
    else:getattr(suite,action)()
