"""V289: leased reuse of the compact producer's working textures."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_water_color as previous
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v289-producer-storage'
PRIOR=BASE.parent/'v288-water-color-disparity'
suite=previous.suite
read,write=previous.read,previous.write
_configure,_prepare,_test_ui=previous.configure,previous.prepare,previous.test_ui
_verify,_bridge,_collect,_deploy=previous.verify,previous.verify_bridge,previous.collect,previous.deploy


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;_configure()
    suite.REGRESSION=BASE.parent/'v289-regression'
    suite.owned.capture.VERSION=289;suite.owned.capture.verify=verify
    suite.CHANGED |= {'AFWCompactTextureStorage.h','AFWCompactResourceMap.h','AFWCompactResourceMapTests.cpp',
        'AFWFinishedFrameStorage.h','AFWFinishedFrameOutput.h','AFWFinishedFrameTests.cpp'}
    previous.proof.BASE=BASE;previous.proof.old.BASE=BASE


def prepare():
    job=_prepare();job['reusableProducerStorage']=True
    job['candidateDefinition']='V289 leased compact producer working textures; current generation validity reset; V288 water/player/UI retained; native renderer retained; no performance claim'
    write(BASE/'scene-job.json',job);return job


def test_ui():
    _test_ui()
    binary=INPUT/'build/vs/Release/OCUAFWCompactResourceMapTests.exe';reports=[]
    for device in ('hardware','warp'):
        report=BASE/f'producer-map-{device}.json'
        suite.private.invoke([binary,device,report],BASE/f'producer-map-{device}.txt')
        r=read(report);assert r['passed'] and r['debugWarnings']==0
        reports.append(dict(path=str(report),sha256=sha(report)))
    write(BASE/'producer-storage-proof.json',dict(binary=str(binary),binarySHA256=sha(binary),reports=reports))
    with (BASE/'producer-storage-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_producer_storage.py'],check=True,stdout=log,stderr=subprocess.STDOUT)


def verify_bridge(**kwargs):
    kwargs['extra_allowed']=set(kwargs.get('extra_allowed',()))|{'reusableProducerStorage'}
    kwargs['extra_sources']=list(kwargs.get('extra_sources',()))+[Path(__file__),Path(__file__).with_name('test_afw_producer_storage.py')]
    kwargs['extra_sources'] += [INPUT/'src'/name for name in ('AFWCompactTextureStorage.h','AFWCompactResourceMap.h','AFWFinishedFrameStorage.h','AFWFinishedFrameOutput.h')]
    kwargs['extra_sources'].append(INPUT/'tests/AFWCompactResourceMapTests.cpp')
    proof=read(BASE/'producer-storage-proof.json')
    kwargs['extra_assets']=list(kwargs.get('extra_assets',()))+[BASE/'producer-storage-tests.txt',BASE/'producer-storage-proof.json']+[Path(r['path']) for r in proof['reports']]
    return _bridge(**kwargs)


def verify():
    configure()
    proof=read(BASE/'producer-storage-proof.json');assert sha(Path(proof['binary']))==proof['binarySHA256']
    for r in proof['reports']:assert sha(Path(r['path']))==r['sha256']
    for device in ('hardware','warp'):
        r=read(BASE/f'producer-map-{device}.json')['producerStorage']
        assert r['passed'] and r['steadyFrames']==64 and r['steadyAllocations']==2
        assert r['detachedReaderProtected'] and r['pressureRejected'] and r['resizeTested'] and r['byteBudgetTested']
        r=read(BASE/f'finished-output-{device}.json')
        assert r['producerStorageTested'] and r['steadyProducerTextureAllocations']<=12
        assert read(suite.REGRESSION/f'manifest-{device}.json')['producerStoragePolicyTested']
    assert '\nOK\n' in (BASE/'producer-storage-tests.txt').read_text()
    _verify()


def storage_evidence(rows):
    rows=list(rows);headers=[r for _,r in rows if r.get('event')=='header']
    ends={r['frame'] for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')}
    frames=[(r['frame'],r['report'].get('producerStorage',{})) for _,r in rows if r.get('event')=='depth_stream_end' and r.get('frame') in ends]
    valid=bool(headers) and all(r.get('reusableProducerStorage') is True for r in headers) and len(ends)==len(frames)==4 and {f for f,_ in frames}==ends
    for _,r in frames:
        valid &= r.get('enabled') is True and r.get('rejections')==0 and r.get('continuousProducer') is False and r.get('performanceMeasured') is False
        valid &= isinstance(r.get('allocations'),int) and r.get('allocations',0)>0
        valid &= 0<r.get('images',0)<=192 and 0<=r.get('pinned',-1)<=r.get('images',0) and 0<r.get('bytes',0)<=3*1024**3
    if frames:
        valid &= frames[-1][1].get('reuses',0)>frames[0][1].get('reuses',0)
        valid &= all(a.get('allocations',0)<=b.get('allocations',0) and a.get('reuses',0)<=b.get('reuses',0) for (_,a),(_,b) in zip(frames,frames[1:]))
    return dict(complete=bool(valid),frames=[dict(frame=f,**r) for f,r in frames],continuousProducer=False,performanceMeasured=False)


def collect():
    configure();_collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    r=read(BASE/'selected-eye-report.json');r['producerStorage']=storage_evidence(rows);r['complete'] &= r['producerStorage']['complete']
    write(BASE/'selected-eye-report.json',r);print('V289 producer storage:',r['complete'])


def deploy():
    _deploy();print('V289 armed: pooled producer textures with protected history/submission readers; rendering math unchanged.')


previous.configure=configure;previous.previous.configure=configure;previous.previous.previous.configure=configure
previous.previous.previous.prior.configure=configure;previous.previous.previous.prior._verify=verify_bridge
suite.configure=configure;suite.prepare=prepare;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'));action=p.parse_args().action
    configure();BASE.mkdir(exist_ok=True)
    if action=='tests':
        suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target','OCUAFWFinishedWaterTests','OCUAFWCompactResourceMapTests','--parallel','4'],BASE/'water-build.txt')
        previous.proof.old.tests();previous.proof.tests();suite.tests()
    elif action in ('verify','deploy','collect'):globals()[action]()
    else:getattr(suite,action)()
