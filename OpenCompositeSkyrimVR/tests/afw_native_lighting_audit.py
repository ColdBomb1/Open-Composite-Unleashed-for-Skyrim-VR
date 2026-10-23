"""V250: independent SSS/deferred compute controls from matching owned inputs."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_hdr_repeat as previous
from afw_hdr_binding_expectations import expected_hdr
from analyze_afw_native_execution import binding_kind
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v250-native-lighting-audit'
PRIOR=BASE.parent/'v249-native-hdr-repeat'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    previous.expected_hdr=expected_hdr
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=250;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeLightingAudit'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWCompactDepthStream.h','AFWCompactConnectedCompute.h',
        'AFWCompactSceneTrial.h','AFWCompactComputeChainTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeLightingAudit']=True
    job['candidateDefinition']='V250 independent original SSS/deferred compute controls use owned screen inputs and prior UAV contents, compare before downstream effects, and preserve all previous HDR/terminal checks'
    write(BASE/'scene-job.json',job)
    r=read(PRIOR/'native-screen-reviewed.json');assert r['complete'] and r['hdrComplete'] and r['terminalComplete']
    files=[PRIOR/n for n in ('native-screen-reviewed.json','native-hdr-repeat-reviewed.json','scene-job.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v249-screen-proof.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-lighting-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_lighting_audit.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-lighting-tests.json',dict(passed=True,testCases=20))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'compute-chain-{device}.json')['nativeLightingAuditTested']
        assert read(BASE/f'manifest-{device}.json')['nativeLightingPolicyTested']
    assert read(BASE/'native-lighting-tests.json')==dict(passed=True,testCases=20)
    proof=BASE/'v249-screen-proof.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_lighting_audit.py'),
        Path(__file__).with_name('afw_hdr_binding_expectations.py'),proof,BASE/'native-lighting-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V250 verified: independent lighting controls, strict HDR/terminal proofs, original inputs and shader bindings.')


def expected_lighting(folder):
    selected=expected_hdr(folder);result={k:{} for k in selected}
    job=read(folder/'scene-job.json')
    programs={p['original']['sha256']:p['connectedCompute'] for p in job['programs']
        if p.get('connectedCompute') in ('burley_sss','deferred_composite')}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={};targets={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame');event=r.get('event')
            if event=='state':states[r['id']]=r
            elif event=='resource':resources[r['id']]=r
            elif event=='native_targets':targets[key]={s['resource']:(s['kind'],s['target']) for s in r['slots']}
            elif event=='command' and key in selected:
                s=states[r['state']];cs=s.get('cs') or {};code=cs.get('sha256');name=programs.get(code)
                if not name:continue
                assert r['kind']=='Dispatch'
                outputs=[]
                for b in cs['bindings']:
                    if binding_kind(b)!=2:continue
                    view=b['view'];d=resources[view['resource']];assert d['kind']==3 and view['dimension']==4
                    outputs.append(dict(slot=b['slot'],width=d['width'],height=d['height'],format=d['format'],
                        target=targets[key].get(view['resource'])))
                outputs.sort(key=lambda x:x['slot'])
                count=1 if name=='burley_sss' else 3
                assert [x['slot'] for x in outputs]==list(range(count))
                assert [x['format'] for x in outputs]==([26] if count==1 else [26,28,34])
                if count==3:assert outputs[0]['target']==(0,1) and outputs[1]['target'] in ((0,4),(0,5)) and outputs[2]['target']==(0,7)
                e=result[key].setdefault(name,dict(dispatches=0,programs={},outputs=outputs,groups=r['groups']))
                assert e['outputs']==outputs and e['groups']==r['groups']
                e['dispatches']+=1;e['programs'][code]=e['programs'].get(code,0)+1
    return result


def accept_lighting(upstream,rows,expected):
    rows=list(rows);found={};duplicate=False
    for run,r in rows:
        key=run,r.get('frame')
        if r.get('event')=='native_lighting_audit_end' and key in expected:
            duplicate |= key in found;found[key]=r
    coverage=upstream.get('complete') is True and len(expected)==2 and set(found)==set(expected) and not duplicate
    exact=True;frames=[]
    for key,wanted in sorted(expected.items()):
        r=found.get(key,{});values=r.get('results',[]);stages={s.get('stage'):s for s in values};report=r.get('report',{})
        good=('deferred_composite' in wanted and set(wanted)<= {'burley_sss','deferred_composite'} and
            len(values)==len(wanted) and set(stages)==set(wanted))
        need=0;details=[]
        for name,e in wanted.items():
            s=stages.get(name,{});pixels=s.get('results',[]);outputs=e['outputs']
            valid=(e['dispatches']==1 and s.get('captured') is True and s.get('draws')==s.get('referenceDraws')==0 and
                s.get('dispatches')==s.get('referenceDispatches')==1 and s.get('programs')==e['programs'] and
                len(pixels)==2*len(outputs) and {(x.get('eye'),x.get('output')) for x in pixels}=={(eye,o['slot']) for eye in (0,1) for o in outputs} and
                all(x.get('available') is True and x.get('comparison',{}).get('available') is True for x in pixels))
            matched=valid and all(x['comparison'].get('changedBytes')==0 for x in pixels)
            by_slot={o['slot']:o for o in outputs}
            for x in pixels:
                if by_slot.get(x.get('output'),{}).get('format')==34 and x.get('available'):
                    motion=x['comparison'].get('motionVectorDifference',{})
                    matched &= motion.get('nativeNonfinitePixels')==motion.get('compactNonfinitePixels')==0
            good &= valid;exact &= matched
            need+=sum(2*x['width']*x['height']*4 for x in outputs)
            details.append(dict(stage=name,coverage=bool(valid),exact=bool(matched),expected=e,comparisons=pixels))
        good &= (report.get('failure')=='' and report.get('diagnostic') is True and report.get('nativeColorSeeds')==0 and
            report.get('referenceUsedByProduction') is False and report.get('readbackBytes')==need<=report.get('readbackBudget',0) and
            0<report.get('allocatedBytes',0)<=report.get('memoryBudget',0))
        coverage &= good;frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),stages=details,report=report))
    return dict(complete=bool(coverage and exact),coverage=bool(coverage),frames=frames,wholePipelineReady=False,performanceMeasured=False,
        note='Original full-stereo compute oracle and compact producer share owned inputs. Native residuals remain separate; no control image is used by production.')


def collect():
    configure();previous.collect();upstream=read(BASE/'native-screen-repeat-report.json')
    if upstream.get('failures'):
        report=dict(complete=False,coverage=False,failures=upstream['failures'],wholePipelineReady=False,performanceMeasured=False)
    else:report=accept_lighting(upstream,events(BASE),expected_lighting(BASE))
    write(BASE/'native-lighting-report.json',report);print('V250 matched lighting result:',report['complete'])


def deploy():
    configure();previous.deploy();print('V250 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
