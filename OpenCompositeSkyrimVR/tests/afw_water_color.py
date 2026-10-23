"""V288: current-material coherent shoreline color disparity experiment."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_water_detail as previous
import afw_water_color_proof as proof
from verify_afw_compact_boundaries import ROOT,INPUT,sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v288-water-color-disparity'
PRIOR=BASE.parent/'v287-water-detail'
suite=previous.suite
read,write=previous.read,previous.write
_configure=previous.configure
_prepare=previous.prepare
_test_ui=previous.test_ui
_verify=previous.verify
_bridge=previous.verify_bridge
_collect=previous.collect
_deploy=previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v288-regression'
    suite.owned.capture.VERSION=288;suite.owned.capture.verify=verify
    suite.CHANGED |= {'afw_water_disparity_analysis.py','AFWCompactWaterInputs.h','AFWCompactWaterInputTests.cpp'}


def prepare():
    job=_prepare();job['finishedWaterColorDisparity']=True
    job['candidateDefinition']='V288 bounded coherent shoreline color lookup using current uniform material optical controls; original depth/player/UI retained; native renderer retained; no performance claim'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    with (BASE/'water-color-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_water_color.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'finishedWaterColorDisparity'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('afw_water_color_proof.py'),
        Path(__file__).with_name('afw_water_disparity_analysis.py'),Path(__file__).with_name('test_afw_water_color.py')]
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'water-color-proof.json',BASE/'water-color-collector-tests.txt']
    return _bridge(**kwargs)


def verify():
    configure();r=read(BASE/'water-color-proof.json')
    assert r['passed'] and r['binary']['sha256']==sha(proof.old.BINARY) and r['shader']['sha256']==sha(proof.old.SHADER)
    assert len(r['frames'])==4 and len(r['recordedFrames'])==2
    assert r['program']==read(BASE/'water-shaders/program.json')
    for report in r['reports']:assert sha(Path(report['path']))==report['sha256']
    for device in ('hardware','warp'):
        assert read(BASE/f'water-{device}/result.json')['materialOpticalGuardTested']
        assert read(BASE/f'water-{device}/result.json')['coherentModel']['passed']
        assert read(suite.REGRESSION/f'manifest-{device}.json')['waterColorDisparityPolicyTested']
    assert '\nOK\n' in (BASE/'water-color-collector-tests.txt').read_text()
    _verify()


def color_evidence(rows):
    rows=list(rows);headers=[r for _,r in rows if r.get('event')=='header']
    warps=[r for _,r in rows if r.get('event')=='finished_frame_warp']
    valid=bool(headers) and all(r.get('finishedWaterColorDisparity') is True for r in headers) and len(warps)==4;frames=[]
    for r in warps:
        w=r.get('waterDetail',{});s=w.get('source',{});values=s.get('optics')
        ok=w.get('model')==1 and w.get('mode')=='current_optically_visible_coherent_lookup' and w.get('applied') is True
        ok &= w.get('opticalControlsFromCurrentMaterial') is True and s.get('opticsReady') is True and s.get('opticsReason')=='current_uniform_material_uploads'
        ok &= isinstance(values,list) and len(values)==3
        if isinstance(values,list) and len(values)==3:
            import math
            ok &= all(isinstance(v,(float,int)) and math.isfinite(v) and v>0 for v in values)
            ok &= [w.get('cutoffGameUnits'),w.get('rangeGameUnits'),w.get('power')]==values
        valid &= ok;frames.append(dict(frame=r.get('frame'),sourceEye=r.get('sourceEye'),optics=values,complete=bool(ok)))
    return dict(complete=bool(valid),frames=frames,qualityCertified=False,performanceMeasured=False)


def collect():
    configure();_collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    r=read(BASE/'selected-eye-report.json');r['waterColorDisparity']=color_evidence(rows);r['complete'] &= r['waterColorDisparity']['complete']
    write(BASE/'selected-eye-report.json',r);print('V288 current-material shoreline lookup:',r['complete'])


def deploy():
    _deploy();print('V288 armed: coherent shoreline lookup using current material controls; bounded quality test, native renderer retained.')


previous.configure=configure;previous.previous.configure=configure;previous.previous.prior.configure=configure;previous.previous.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target','OCUAFWFinishedWaterTests','--parallel','4'],BASE/'water-build.txt')
        proof.old.BASE=BASE;proof.old.tests();proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
