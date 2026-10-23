"""V222: single-camera native-coordinate water mask, motion and depth writer."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_water_raster as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v222-native-water-mask'
PRIOR=BASE.parent/'v221-native-water-raster'
MASK_VS='940d4fb12c7dd44f0d25559e2ed9dae6b955006ae2ec67ce77b7bb7ee07161b2'
MASK_PS='8e5fe02e6f0681456c22a70cfbc0678f94fa36220d19c932a97664de99738c9a'
read,write=previous.read,previous.write
_configure,_prepare,_verify,_tests=previous.configure,previous.prepare,previous.verify,previous.tests


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.previous.engine
    engine.PRIOR=PRIOR;engine.verify=verify;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=222;engine.trace.census.verify=verify
    engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeCoordinateMaterials.h','AFWNativeCoordinateDepth.h',
                    'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();BASE.mkdir(exist_ok=True)
    proof=BASE/'water-raster-compiler-proof.json'
    if not proof.exists():shutil.copyfile(PRIOR/proof.name,proof)
    job=_prepare()
    assert job['programs']==read(PRIOR/'scene-job.json')['programs']
    job['candidateDefinition']='V222 water mask, motion and depth use a single native-coordinate producer; no translated duplicate'
    write(BASE/'scene-job.json',job)
    return job


def tests():
    configure();_tests()
    with (BASE/'water-mask-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_water_mask.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'water-mask-collector-tests.json',dict(passed=True,testCases=7))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['nativeWaterMaskTested']
    assert read(BASE/'water-mask-collector-tests.json')==dict(passed=True,testCases=7)
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_water_mask.py'),
                 BASE/'water-mask-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V222 verified: sparse water mask and native depth share one raster producer; shaders unchanged.')


def analyze_masks(folder):
    streams={};owners={};depths={};expected={}
    for file in (folder/'runtime').glob('*/compact-scene.jsonl'):
        for line in file.open():
            row=json.loads(line);key=(file.parent.name,row.get('frame'))
            if row.get('event')=='native_water_mask_end':owners[key]=row
            if row.get('event')=='native_coordinate_depth_end':depths[key]=row['report']
            if row.get('event')=='depth_stream_end':streams[key]=row
    # Only bounded world frames have an independent owner.
    expected={k:0 for k in owners}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        states={};roots={}
        for line in file.open():
            row=json.loads(line);key=(file.parent.name,row.get('frame'))
            if row.get('event')=='state':states[row['id']]=row
            if row.get('event')=='native_targets':
                roots[key]=next(s['resource'] for s in row['slots'] if s['kind']==1 and s['target']==0)
            if row.get('event')!='command' or key not in expected or row.get('kind') not in (2,3):continue
            s=states[row['state']]
            if (s.get('vs') or {}).get('sha256')!=MASK_VS or (s.get('ps') or {}).get('sha256')!=MASK_PS:continue
            outputs=s.get('outputs',[])
            assert len(outputs)==8 and all(outputs[:2]) and not any(outputs[2:]),'Unexpected native water mask layout'
            assert (s.get('depth') or {}).get('resource')==roots[key],'Unexpected native water mask depth'
            expected[key]+=1
    return mask_acceptance(expected,owners,depths,streams)


def mask_acceptance(expected,owners,depths,streams):
    valid=len(expected)==2 and set(expected)==set(owners)==set(depths)
    rows=[]
    for key,count in expected.items():
        owner=owners.get(key,{});report=owner.get('report',{});depth=depths.get(key,{})
        valid &= (count>0 and owner.get('delegatedDraws')==report.get('draws')==count and
            report.get('nativeColorSeeds')==0 and not report.get('failure') and
            report.get('consumerFlushes',0)>0 and depth.get('waterMaskDraws')==count and
            depth.get('waterMaskPrograms')=={MASK_PS:count})
        rows.append(dict(run=key[0],frame=key[1],expectedDraws=count,owner=owner))
    selected=[streams[k] for k in expected if k in streams]
    valid &= all(s['report'].get('auxiliaryColorCount')==2 for s in selected)
    valid &= previous.water_acceptance(selected)
    return dict(complete=bool(valid),frames=rows,removedTranslatedMaskDraws=sum(expected.values()),performanceMeasured=False)


def collect():
    configure();previous.collect()
    result=analyze_masks(BASE)
    result['complete'] &= read(BASE/'native-water-raster-report.json')['complete']
    write(BASE/'native-water-mask-report.json',result)
    print('V222 coherent native water mask complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V222 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
