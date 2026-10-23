"""V247: batch native-coordinate HDR reduction and bloom with independent controls."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_native_hdr_batch as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v247-native-terminal-batch'
PRIOR=BASE.parent/'v246-native-hdr-batch'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
PROGRAMS={
 'tonemap':('37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d',{41},False),
 'fullscreen_vr':('eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a',{114},False),
 'ui_composite':('622b98f7c48ed59f924f1ffdff5948acb710fca80f08ceb09b9c5903be6d73f4',{114},False)}


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=247;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeTerminalSampling'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h',
        'AFWCompactHDRTests.cpp','AFWCompactManifestTests.cpp','AFWNativeTerminalTests.h'}


def prepare():
    configure();job=_prepare();job['nativeTerminalSampling']=True
    job['candidateDefinition']='V247 tone mapping, final copy and UI composition use original native-coordinate shaders with owned per-pass stencil masks and independent references'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('native-hdr-report.json','native-volumetric-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:2])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v246-hdr-proof.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-terminal-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_terminal_batch.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-terminal-tests.json',dict(passed=True,testCases=15))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        r=read(BASE/f'bloom-chain-{device}.json')
        assert r['nativeTerminalTested'] and r['nativeTerminalIntegrated'] and len(r['nativeCases'])==8
        assert read(BASE/f'manifest-{device}.json')['nativeTerminalPolicyTested']
    assert read(BASE/'native-terminal-tests.json')==dict(passed=True,testCases=15)
    assert read(BASE/'scene-job.json')['nativeTerminalSampling'] is True
    proof=BASE/'v246-hdr-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    source=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/tests/AFWNativeTerminalTests.h'
    snapshot=BASE/'source-snapshots'/source.name;__import__('shutil').copyfile(source,snapshot)
    result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_terminal_batch.py'),proof,BASE/'native-terminal-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V247 verified: three terminal stages, owned history, native coordinates, strict references.')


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
                name=names[0];d=resources[rid];assert d['format']==28
                e=result[key].setdefault(name,dict(draws=0,programs={},width=d['width'],height=d['height'],bytesPerPixel=4,target=target))
                e['draws']+=1;e['programs'][code]=e['programs'].get(code,0)+1
    return result


def accept(prior,rows,expected):
    found={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_terminal_batch_end' and key in expected:
            duplicate|=key in found;found[key]=r
    coverage=prior.get('complete') is True and len(expected)==2 and set(found)==set(expected) and not duplicate
    frames=[]
    for key,expect in sorted(expected.items()):
        r=found.get(key,{});report=r.get('report',{});values=r.get('results',[]);stages={s.get('stage'):s for s in values}
        p=r.get('producer',{});pr=p.get('report',{});pv=p.get('stages',[]);produced={s.get('stage'):s for s in pv}
        good=(set(expect)==set(PROGRAMS) and len(values)==3 and set(stages)==set(PROGRAMS) and p.get('enabled') is True and len(pv)==3 and set(produced)==set(PROGRAMS))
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
                owner.get('nativeColorSeeds')==0 and owner.get('depthCopies')==0 and owner.get('ownedStencilCopies')==2 and owner.get('ownedStencilCopyBytes')==2*expect['tonemap']['width']*expect['tonemap']['height']*4 and 0<owner.get('allocatedBytes',0)<=owner.get('memoryBudget',0))
        good &= (pr.get('readbackBytes')==0 and report.get('readbackBytes')==readback<=report.get('readbackBudget',0))
        coverage &= good;frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=stage_results,report=report,producer=p))
    exact=coverage and all(s['exact'] for f in frames for s in f['stages'])
    return dict(complete=bool(exact),coverage=bool(coverage),allThreeExact=bool(exact),frames=frames,wholePipelineReady=False,performanceMeasured=False,
        note='Three independent original-shader controls use the same owned inputs. Production never consumes control outputs. Actual-native differences remain separate.')


def collect():
    configure();previous.collect()
    prior=read(BASE/'native-hdr-report.json')
    if prior.get('failures'):
        result=dict(complete=False,coverage=False,allThreeExact=False,frames=[],failures=prior['failures'],
            wholePipelineReady=False,performanceMeasured=False,note='Earlier captured stage aborted; no partial HDR result is accepted.')
    else:result=accept(prior,events(BASE),expected(BASE))
    write(BASE/'native-terminal-report.json',result)
    print('V247 all three terminal stages exact:',result['complete'])


def deploy():
    configure();previous.deploy();print('V247 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
