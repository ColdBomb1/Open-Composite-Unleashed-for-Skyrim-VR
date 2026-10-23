"""V223: connect remaining screen-mask readers to the independent shadow owner."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_native_water_mask as previous
import afw_world_water_selection as water_selection
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v223-connected-shadow-input'
PRIOR=BASE.parent/'v222-native-water-mask'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.previous.previous.engine
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=223;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'connectedShadowMask'}
    engine.CHANGED={'AFWNativeShadowMask.h','AFWNativeCoordinateDepth.h','AFWCompactDepthStream.h',
                    'AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare()
    assert read(PRIOR/'native-water-mask-report.json')['complete']
    evidence=[]
    for name in ('native-water-mask-report.json','native-water-raster-report.json','geometry-depth-owner-report.json'):
        path=PRIOR/name
        assert read(path)['complete']
        evidence.append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'v222-evidence.json',dict(complete=True,reports=evidence))
    job['connectedShadowMask']=True
    job['candidateDefinition']='V223 independent shadow-mask owner feeds all image readers; no native shadow color import'
    write(BASE/'scene-job.json',job)
    return job


def tests():
    configure();_tests()
    with (BASE/'shadow-input-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_connected_shadow_input.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'shadow-input-collector-tests.json',dict(passed=True,testCases=7))
    with (BASE/'world-water-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_world_water_selection.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'world-water-collector-tests.json',dict(passed=True,testCases=11))


def verify():
    configure();_verify()
    assert read(BASE/'scene-job.json')['connectedShadowMask']
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['connectedShadowInputTested']
        assert read(BASE/f'manifest-{device}.json')['connectedShadowPolicyTested']
    assert read(BASE/'shadow-input-collector-tests.json')==dict(passed=True,testCases=7)
    assert read(BASE/'world-water-collector-tests.json')==dict(passed=True,testCases=11)
    result=read(BASE/'verification.json')
    for evidence in read(BASE/'v222-evidence.json')['reports']:
        assert sha(Path(evidence['path']))==evidence['sha256']
    for path in (Path(__file__),Path(__file__).with_name('test_afw_connected_shadow_input.py'),
                 Path(water_selection.__file__),Path(__file__).with_name('test_afw_world_water_selection.py'),
                 BASE/'world-water-collector-tests.json',BASE/'shadow-input-collector-tests.json',BASE/'v222-evidence.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V223 verified: owned shadow input, cached revisions, no native color fallback.')


def shadow_acceptance(expected,owners,streams,water_complete):
    valid=water_complete and len(expected)==2 and set(owners)==set(expected)==set(streams)
    rows=[]
    for key,e in expected.items():
        owner=owners.get(key,{});s=streams.get(key,{}).get('report',{})
        seeds=s.get('nativeSeedAudit',{})
        shadow_seeds=[image for image in seeds.get('images',[]) if any(
            b.get('input',{}).get('kind')==0 and b.get('input',{}).get('target')==18
            for b in image.get('bindings',[]))]
        valid &= (owner.get('producerDraws')==e['producers']>0 and
                  owner.get('consumerReads')==e['readers']>0 and
                  owner.get('nativeColorSeeds')==0 and not shadow_seeds and
                  s.get('ownedShadowImports',0)>0 and s.get('ownedShadowImports',0)<=e['readers'] and
                  s.get('ownedShadowRevision')==owner.get('revision') and
                  s.get('auxiliaryColorCount')==3 and not s.get('failures') and s.get('fullscreenDraws')==17)
        rows.append(dict(run=key[0],frame=key[1],expected=e,owner=owner,
                         imports=s.get('ownedShadowImports'),nativeShadowSeeds=shadow_seeds))
    return dict(complete=bool(valid),frames=rows,performanceMeasured=False,wholePipelineReady=False)


def collect():
    configure();previous.collect()
    geometry=read(BASE/'geometry-depth-owner-report.json')
    raster=water_selection.select_world_water(read(BASE/'native-water-raster-report.json')['frames'],geometry)
    write(BASE/'native-water-raster-report.json',raster)
    mask=water_selection.analyze_masks(BASE)
    mask['complete'] &= raster['complete']
    write(BASE/'native-water-mask-report.json',mask)
    keys={(r['run'],r['frame']) for r in geometry['expected']}
    owners={};streams={};expected={k:dict(producers=0,readers=0) for k in keys}
    for f in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in f.open():
            r=json.loads(line);k=(f.parent.name,r.get('frame'))
            if r.get('event')=='owned_shadow_consumers_end':
                assert k not in owners;owners[k]=r
            if r.get('event')=='depth_stream_end' and k in keys:streams[k]=r
    for f in (BASE/'runtime').glob('*/execution.jsonl'):
        states={};resources={}
        for line in f.open():
            r=json.loads(line);k=(f.parent.name,r.get('frame'))
            if r.get('event')=='state':states[r['id']]=r
            if r.get('event')=='native_targets':
                resources[k]=next(s['resource'] for s in r['slots'] if s['kind']==0 and s['target']==18)
            if r.get('event')!='command' or k not in keys:continue
            s=states[r['state']];rid=resources[k]
            if any(x and x.get('resource')==rid for x in s.get('outputs',[])):expected[k]['producers']+=1
            if any((b.get('view') or {}).get('resource')==rid for stage in ('vs','ps','cs')
                   for b in (s.get(stage) or {}).get('bindings',[])):expected[k]['readers']+=1
    result=shadow_acceptance(expected,owners,streams,read(BASE/'native-water-mask-report.json')['complete'])
    write(BASE/'connected-shadow-input-report.json',result)
    print('V223 connected shadow inputs complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V223 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
