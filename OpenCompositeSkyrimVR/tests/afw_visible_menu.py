"""V272: qualify visible menu UI after the same complete private-eye pipeline."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_target_ui as suite
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v272-menu-ui'
PRIOR=BASE.parent/'v271-target-ui'
_configure=suite.configure
_verify=suite.verify
_test_ui=suite.test_ui
read,write=suite.read,suite.write


def configure():
    suite.BASE=BASE;suite.PRIOR=PRIOR;suite.REGRESSION=BASE.parent/'v272-regression'
    suite.CHANGED |= {'AFWNativeExecutionCapture.h','AFWNativeExecutionTests.cpp','afw_target_ui.py',
                      'afw_owned_warp.py','afw_finished_output.py'}
    _configure();suite.owned.capture.VERSION=272;suite.owned.capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'selected-eye-report.json')['complete']
    job=read(PRIOR/'scene-job.json')
    job.update(connectedColorPhase=4,finishedPlayerPrograms=read(BASE/'shaders/programs.json'),
        finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        candidateDefinition='V272 four alternating finished-eye menu frames with current target UI after world/player reconstruction; visible-menu proof, no presentation change')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def test_ui():
    _test_ui()
    for name,pattern in [('menu-collector-tests.txt','test_afw_visible_menu.py'),('output-boundary-tests.txt','test_afw_finished_output.py')]:
        with (BASE/name).open('w') as log:
            subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                '-p',pattern],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify():
    configure()
    assert read(BASE/'scene-job.json')['connectedColorPhase']==4
    for device in ('hardware','warp'):
        r=read(suite.REGRESSION/f'manifest-{device}.json');assert r['menuSequenceTested']
    for name in ('menu-collector-tests.txt','output-boundary-tests.txt'):assert '\nOK\n' in (BASE/name).read_text()
    _verify(extra_allowed={'connectedColorPhase'},extra_sources=[Path(__file__),Path(__file__).with_name('test_afw_visible_menu.py')],
            extra_assets=[BASE/'menu-collector-tests.txt',BASE/'output-boundary-tests.txt'])


def visible_menu_evidence(rows,result):
    headers=[r for _,r in rows if r.get('event')=='header']
    frames=[r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    ui=result.get('targetUI',{});files=ui.get('frames',[])[-2:]
    valid=bool(result.get('complete')) and ui.get('complete') is True and len(frames)==4
    valid &= bool(headers) and all(h.get('colorSequenceFrameLimit')==4 for h in headers)
    valid &= all(f.get('phase')==4 and f.get('colorPhase')==4 for f in frames)
    valid &= len(files)==2 and all(f.get('sourceUIChangedPixels',0)>0 and f.get('targetUIChangedPixels',0)>0 for f in files)
    return dict(complete=bool(valid),visibleSourceAndTargetFrames=sum(f.get('sourceUIChangedPixels',0)>0 and f.get('targetUIChangedPixels',0)>0 for f in files))


def collect():
    configure();suite.collect(phase=4,require_player=False)
    rows=[(path.parent.name,json.loads(line)) for path in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in path.open()]
    result=read(BASE/'selected-eye-report.json')
    result['visibleMenu']=visible_menu_evidence(rows,result);result['complete'] &= result['visibleMenu']['complete']
    write(BASE/'selected-eye-report.json',result);print('V272 visible menu capture:',result['complete'])


suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'))
    action=p.parse_args().action
    if action in ('verify','collect'):globals()[action]()
    else:getattr(suite,action)()
