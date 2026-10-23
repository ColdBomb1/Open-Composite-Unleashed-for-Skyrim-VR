"""V224: own UI projection before final composition; eliminate its native color import."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_connected_shadow_input as previous
from afw_native_water_mask import MASK_PS, MASK_VS
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v224-connected-ui'
PRIOR=BASE.parent/'v223-connected-shadow-input'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
UI_VS='d73502ad118c3187fc70c603be4047566c30113dff71ee3d711a5d43a2db657d'
UI_PS='a8d064f5f45aee1f8366327329cb62b72472279e67d3385115869806b773f309'


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.previous.previous.previous.engine
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=224;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'connectedUI'}
    engine.CHANGED={'AFWNativeCoordinateMaterials.h','AFWNativeCoordinateDepth.h','AFWCompactDepthStream.h',
                    'AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare()
    evidence=[]
    for name in ('connected-shadow-input-report.json','native-water-mask-report.json','native-water-raster-report.json','geometry-depth-owner-report.json'):
        path=PRIOR/name
        assert read(path)['complete']
        evidence.append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'v223-evidence.json',dict(complete=True,reports=evidence))
    job['connectedUI']=True
    job['candidateDefinition']='V224 owned per-eye UI projection feeds final composition without native rendered UI color import'
    write(BASE/'scene-job.json',job)
    return job


def tests():
    configure();_tests()
    with (BASE/'ui-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_connected_ui.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'ui-collector-tests.json',dict(passed=True,testCases=10))


def verify():
    configure();_verify()
    assert read(BASE/'scene-job.json')['connectedUI']
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['connectedUIInputTested']
        assert read(BASE/f'manifest-{device}.json')['connectedUIPolicyTested']
    assert read(BASE/'ui-collector-tests.json')==dict(passed=True,testCases=10)
    result=read(BASE/'verification.json')
    for evidence in read(BASE/'v223-evidence.json')['reports']:
        assert sha(Path(evidence['path']))==evidence['sha256']
    for path in (Path(__file__),Path(__file__).with_name('test_afw_connected_ui.py'),
                 BASE/'ui-collector-tests.json',BASE/'v223-evidence.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V224 verified: independent UI projection, preserved scene depth, exact per-eye UI controls.')


def accept_ui(expected,owners,streams,inherited_complete):
    valid=inherited_complete and len(expected)==2 and set(expected)==set(owners)==set(streams)
    rows=[]
    for key,e in expected.items():
        o=owners.get(key,{});s=streams.get(key,{}).get('report',{});producer=o.get('owner',{})
        seeds=[b['input'] for im in s.get('nativeSeedAudit',{}).get('images',[]) for b in im.get('bindings',[])]
        ui_seeds=[b for b in seeds if b.get('kind')==0 and b.get('target')==14]
        results=o.get('results',[])
        valid &= (e.get('unknownWriters')==0 and o.get('producerDraws')==o.get('depthDraws')==producer.get('draws')==e['producers']>0 and
                  o.get('consumerReads')==e['readers']>0 and not producer.get('failure','missing') and
                  o.get('nativeColorSeeds')==producer.get('nativeColorSeeds')==0 and not ui_seeds and
                  o.get('readbackBudgetAvailable') is True and len(results)==2 and {r.get('eye') for r in results}=={0,1} and
                  all(r.get('available') and r.get('comparison',{}).get('changedBytes')==0 for r in results) and
                  s.get('auxiliaryColorCount')==4 and s.get('fullscreenDraws')==17 and not s.get('failures'))
        rows.append(dict(run=key[0],frame=key[1],expected=e,owner=o,nativeUISeeds=ui_seeds,remainingNativeInputs=seeds))
    # Only initial history bootstrap inputs may remain; the next world frame is
    # required to have no native image imports at all. UI assets remain external.
    if rows:
        valid &= not sorted(rows,key=lambda r:r['frame'])[-1]['remainingNativeInputs']
    return dict(complete=bool(valid),frames=rows,performanceMeasured=False,wholePipelineReady=False)


def collect():
    configure();previous.collect()
    geometry=read(BASE/'geometry-depth-owner-report.json')
    keys={(r['run'],r['frame']) for r in geometry['expected']}
    owners={};streams={};masks={};depths={};shadows={}
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in file.open():
            r=json.loads(line);k=(file.parent.name,r.get('frame'));e=r.get('event')
            if k not in keys:continue
            mapping={'owned_ui_end':owners,'depth_stream_end':streams,'native_water_mask_end':masks,
                     'native_coordinate_depth_end':depths,'owned_shadow_consumers_end':shadows}.get(e)
            if mapping is not None:
                assert k not in mapping,(e,k)
                mapping[k]=r['report'] if e=='native_coordinate_depth_end' else r
    expected={k:dict(producers=0,readers=0,unknownWriters=0) for k in keys}
    shadow_expected={k:dict(producers=0,readers=0) for k in keys};mask_expected={k:0 for k in keys}
    for file in (BASE/'runtime').glob('*/execution.jsonl'):
        states={};roots={}
        for line in file.open():
            r=json.loads(line);k=(file.parent.name,r.get('frame'));e=r.get('event')
            if e=='state':states[r['id']]=r
            if e=='native_targets':roots[k]={(s['kind'],s['target']):s['resource'] for s in r['slots']}
            if e!='command' or k not in keys:continue
            s=states[r['state']];rt=roots[k];outputs=[v.get('resource') for v in s.get('outputs',[]) if v]
            inputs=[(b.get('view') or {}).get('resource') for stage in ('vs','ps','cs') for b in (s.get(stage) or {}).get('bindings',[])]
            if rt[0,14] in outputs:
                expected[k]['producers']+=1
                if r.get('kind') not in (2,3) or (s.get('vs') or {}).get('sha256')!=UI_VS or (s.get('ps') or {}).get('sha256')!=UI_PS:
                    expected[k]['unknownWriters']+=1
            if rt[0,14] in inputs:expected[k]['readers']+=1
            if rt[0,18] in outputs:shadow_expected[k]['producers']+=1
            if rt[0,18] in inputs:shadow_expected[k]['readers']+=1
            if r.get('kind') in (2,3) and (s.get('vs') or {}).get('sha256')==MASK_VS and (s.get('ps') or {}).get('sha256')==MASK_PS:
                assert len(outputs)==2 and (s.get('depth') or {}).get('resource')==rt[1,0]
                mask_expected[k]+=1
    # Requalify the original evidence with the fourth, explicitly owned UI slot.
    mask=previous.water_selection.mask_acceptance(mask_expected,masks,depths,streams,auxiliary_colors=4)
    mask['complete'] &= read(BASE/'native-water-raster-report.json')['complete']
    write(BASE/'native-water-mask-report.json',mask)
    shadow_valid=mask['complete'] and set(shadows)==keys==set(streams)
    for k,e in shadow_expected.items():
        o=shadows.get(k,{});s=streams.get(k,{}).get('report',{})
        seeds=[b['input'] for im in s.get('nativeSeedAudit',{}).get('images',[]) for b in im.get('bindings',[])]
        shadow_valid &= (o.get('producerDraws')==e['producers']>0 and o.get('consumerReads')==e['readers']>0 and
            o.get('nativeColorSeeds')==0 and 0<s.get('ownedShadowImports',0)<=e['readers'] and
            s.get('ownedShadowRevision')==o.get('revision') and not any(b.get('kind')==0 and b.get('target')==18 for b in seeds) and
            s.get('auxiliaryColorCount')==4 and s.get('fullscreenDraws')==17 and not s.get('failures'))
    write(BASE/'connected-shadow-input-report.json',dict(complete=bool(shadow_valid),expected=[dict(run=k[0],frame=k[1],**e) for k,e in shadow_expected.items()],performanceMeasured=False))
    result=accept_ui(expected,owners,streams,shadow_valid)
    write(BASE/'connected-ui-report.json',result)
    print('V224 owned UI complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V224 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
