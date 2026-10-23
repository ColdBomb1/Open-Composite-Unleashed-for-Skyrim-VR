"""V246: batch native-coordinate HDR reduction and bloom with independent controls."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_native_volumetric_history as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v246-native-hdr-batch'
PRIOR=BASE.parent/'v245-native-volumetric-history'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
PROGRAMS={
 'hdr_color':('74575925d52b1e609a7ac4f721c5ac5a9654d7d8facac3bc706e02fddfd78d00',{26},False),
 'hdr_luminance':('70d0038ddf5a115d2fdda4c657e589df2c13f743be419b2a8e46f6125a3d01b4',{27},False),
 'hdr_reduce_28':('d2457159c4cd5ffd24170638f9766dcc4abccfdbbbe31b420c546d598e37ee34',{28},False),
 'hdr_reduce_29':('d2457159c4cd5ffd24170638f9766dcc4abccfdbbbe31b420c546d598e37ee34',{29},False),
 'hdr_reduce_30':('d2457159c4cd5ffd24170638f9766dcc4abccfdbbbe31b420c546d598e37ee34',{30},False),
 'hdr_adapt':('0044c044b54907019fd94087444018f0200f92ae8959a9c8e8b7d6eee4dc8aef',{31,33},False),
 'bloom_vertical':('101a41414554a1bf106a7ec4d2fb7c0d6485bd269013455015afd25b994d07c1',{22},False),
 'bloom_horizontal':('ca4869ffe8d269be5463fab1e994d5cb849d2b42efbf8a1f727311de204e05a2',{24},False)}


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=246;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeHDRSampling'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h',
        'AFWCompactHDRTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeHDRSampling']=True
    job['candidateDefinition']='V246 eight-stage HDR and bloom batch uses original shader math and sampling coordinates, isolated owned inputs and output regions, plus independent matching-input references'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('native-volumetric-report.json','native-gaussian-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:2])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v245-volumetric-proof.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-hdr-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_hdr_batch.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-hdr-tests.json',dict(passed=True,testCases=14))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        r=read(BASE/f'bloom-chain-{device}.json')
        assert r['nativeHDRTested'] and len(r['nativeCases'])==8
        assert read(BASE/f'manifest-{device}.json')['nativeHDRPolicyTested']
    assert read(BASE/'native-hdr-tests.json')==dict(passed=True,testCases=14)
    assert read(BASE/'scene-job.json')['nativeHDRSampling'] is True
    proof=BASE/'v245-volumetric-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_hdr_batch.py'),proof,BASE/'native-hdr-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V246 verified: eight HDR/bloom stages, owned history, native coordinates, strict references.')


def expected(folder):
    selected=previous.expected(folder);result={k:{} for k in selected}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={};targets={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame');event=r.get('event')
            if event=='state':states[r['id']]=r
            elif event=='resource':resources[r['id']]=r
            elif event=='native_targets':targets[key]={s['resource']:(s['kind'],s['target']) for s in r['slots']}
            elif event=='command' and key in selected:
                state=states[r['state']];code=(state.get('ps') or {}).get('sha256')
                names=[name for name,(h,_,_) in PROGRAMS.items() if h==code]
                if not names:continue
                rid=state['outputs'][0]['resource'];kind,target=targets[key][rid]
                names=[n for n in names if target in PROGRAMS[n][1]];assert kind==0 and len(names)==1
                name=names[0];d=resources[rid];assert d['format']==26
                e=result[key].setdefault(name,dict(draws=0,programs={},width=d['width'],height=d['height'],bytesPerPixel=4,target=target))
                e['draws']+=1;e['programs'][code]=e['programs'].get(code,0)+1
    return result


def accept(prior,rows,expected):
    found={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_hdr_batch_end' and key in expected:
            duplicate|=key in found;found[key]=r
    coverage=prior.get('complete') is True and len(expected)==2 and set(found)==set(expected) and not duplicate
    frames=[]
    for key,expect in sorted(expected.items()):
        r=found.get(key,{});report=r.get('report',{});values=r.get('results',[]);stages={s.get('stage'):s for s in values}
        p=r.get('producer',{});pr=p.get('report',{});pv=p.get('stages',[]);produced={s.get('stage'):s for s in pv}
        good=(set(expect)==set(PROGRAMS) and len(values)==8 and set(stages)==set(PROGRAMS) and p.get('enabled') is True and len(pv)==8 and set(produced)==set(PROGRAMS))
        stage_results=[];readback=0
        for name,e in expect.items():
            s=stages.get(name,{});pixels=s.get('results',[]);prod=produced.get(name,{})
            valid=(e.get('target') in PROGRAMS[name][1] and e['draws']==1 and s.get('captured') is True and
                s.get('draws')==1 and s.get('referenceDraws')==2 and s.get('dispatches')==0 and s.get('referenceDispatches')==0 and s.get('programs')==e['programs'] and
                len(pixels)==2 and {(v.get('eye'),v.get('output')) for v in pixels}=={(0,0),(1,0)} and
                all(v.get('available') is True and v.get('comparison',{}).get('available') is True for v in pixels) and
                prod.get('draws')==1 and prod.get('cameraDraws')==2 and prod.get('referenceDraws')==0 and prod.get('dispatches')==0 and
                prod.get('cameraDispatches')==0 and prod.get('referenceDispatches')==0 and prod.get('exports')==1 and prod.get('programs')==e['programs'])
            exact=valid and all(v['comparison'].get('changedBytes')==0 for v in pixels)
            good &= valid;readback+=4*((e['width']+1)//2)*e['height']*e['bytesPerPixel']
            stage_results.append(dict(stage=name,coverage=bool(valid),exact=bool(exact),comparisons=pixels,expected=e))
        for owner,diagnostic in ((report,True),(pr,False)):
            good &= (owner.get('failure')=='' and owner.get('diagnostic') is diagnostic and owner.get('referenceUsedByProduction') is False and
                owner.get('nativeColorSeeds')==0 and owner.get('depthCopies')==0 and 0<owner.get('allocatedBytes',0)<=owner.get('memoryBudget',0))
        good &= (pr.get('readbackBytes')==0 and report.get('readbackBytes')==readback<=report.get('readbackBudget',0))
        coverage &= good;frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=stage_results,report=report,producer=p))
    exact=coverage and all(s['exact'] for f in frames for s in f['stages'])
    return dict(complete=bool(exact),coverage=bool(coverage),allEightExact=bool(exact),frames=frames,wholePipelineReady=False,performanceMeasured=False,
        note='Eight independent original-shader controls use the same owned inputs. Production never consumes control outputs. Actual-native differences remain separate.')


def collect():
    configure();previous.collect()
    prior=read(BASE/'native-volumetric-report.json')
    if prior.get('failures'):
        result=dict(complete=False,coverage=False,allEightExact=False,frames=[],failures=prior['failures'],
            wholePipelineReady=False,performanceMeasured=False,note='Earlier captured stage aborted; no partial HDR result is accepted.')
    else:result=accept(prior,events(BASE),expected(BASE))
    write(BASE/'native-hdr-report.json',result)
    print('V246 all eight HDR/bloom stages exact:',result['complete'])


def deploy():
    configure();previous.deploy();print('V246 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
