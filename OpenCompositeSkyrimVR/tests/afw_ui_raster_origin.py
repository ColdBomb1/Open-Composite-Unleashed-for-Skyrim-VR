"""V273: retain native UI raster precision while shading one selected eye."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_visible_menu as menu
from verify_afw_compact_boundaries import ROOT, INPUT

suite=menu.suite
read,write=menu.read,menu.write
BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v273-ui-raster-origin'
PRIOR=BASE.parent/'v272-menu-ui'


def configure():
    menu.BASE=BASE;menu.PRIOR=PRIOR
    menu.configure()
    suite.REGRESSION=BASE.parent/'v273-regression'
    suite.CHANGED |= {'AFWFinishedFrameUI.h','AFWRetainedUIDraw.h','AFWFinishedUITests.cpp','ui-depth.hlsl','ui-compose.hlsl'}
    suite.owned.capture.VERSION=273;suite.owned.capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    # V272 was NOT a pass: its second source-control image differed at 384
    # antialiased pixels. Retain that result and fix its native raster origin.
    previous=read(PRIOR/'selected-eye-report.json')
    assert previous['complete'] is False
    assert [f['sourceControlMismatchedBytes'] for f in previous['targetUI']['frames'][-2:]]==[0,882]
    assert previous['visibleMenu']['visibleSourceAndTargetFrames']==2
    assert read(BASE.parent/'v271-target-ui/selected-eye-report.json')['complete']
    job=read(PRIOR/'scene-job.json')
    job.update(finishedPlayerPrograms=read(BASE/'shaders/programs.json'),finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        candidateDefinition='V273 exact native UI raster origin, one selected-eye scissor per replay, compact final composition; four visible-menu frames, no presentation change')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def test_ui():
    menu.test_ui()
    with (BASE/'raster-origin-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_ui_raster_origin.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify():
    configure()
    for device in ('hardware','warp'):
        result=read(BASE/f'ui-{device}/result.json')
        assert result['nativeRasterCoordinates'] and result['fullWidthPrecisionTested'] and result['bothEyePixelsExact']
        assert all(r['rasterWidth']==r['width']*2 and r['shadedEyesPerReplay']==1 for r in result['results'])
    assert '\nOK\n' in (BASE/'raster-origin-tests.txt').read_text()
    assert read(BASE/'scene-job.json')['connectedColorPhase']==4
    for device in ('hardware','warp'):assert read(suite.REGRESSION/f'manifest-{device}.json')['menuSequenceTested']
    for name in ('menu-collector-tests.txt','output-boundary-tests.txt'):assert '\nOK\n' in (BASE/name).read_text()
    menu._verify(extra_allowed={'connectedColorPhase'},extra_sources=[Path(__file__),Path(__file__).with_name('test_afw_ui_raster_origin.py')],
        extra_assets=[BASE/name for name in ('raster-origin-tests.txt','menu-collector-tests.txt','output-boundary-tests.txt')])


def raster_evidence(rows):
    events=[r for _,r in rows if r.get('event')=='finished_frame_ui']
    valid=len(events)==4 and all(r.get('nativeRasterCoordinates') is True and
        r.get('rasterWidth')==r.get('width',0)*2 and r.get('shadedEyesPerReplay')==1 for r in events)
    return dict(complete=valid,selectedEyeFrames=len(events))


def collect():
    configure();suite.collect(phase=4,require_player=False)
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    result=read(BASE/'selected-eye-report.json')
    result['visibleMenu']=menu.visible_menu_evidence(rows,result)
    result['nativeUIRaster']=raster_evidence(rows)
    result['complete'] &= result['visibleMenu']['complete'] and result['nativeUIRaster']['complete']
    write(BASE/'selected-eye-report.json',result);print('V273 native UI raster capture:',result['complete'])


suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'))
    action=p.parse_args().action
    if action in ('verify','collect'):globals()[action]()
    else:getattr(suite,action)()
