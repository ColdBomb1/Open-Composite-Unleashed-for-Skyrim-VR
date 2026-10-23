"""V249: batch state, input, and repeated-output audits across all HDR/bloom stages."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_terminal_repeat as previous
import afw_native_hdr_batch as hdr
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v249-native-hdr-repeat'
PRIOR=BASE.parent/'v248-native-terminal-repeat'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
STATE_CHECKS=previous.STATE_CHECKS


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=249;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeTerminalSampling'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWNativeScreenAudit.h','AFWCompactDepthStream.h',
        'AFWNativeTerminalTests.h','AFWCompactHDRTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V249 all-eight HDR/bloom original-repeat, actual graphics-state and exact input comparisons, with per-stage storage release and a bounded aggregate readback budget'
    write(BASE/'scene-job.json',job)
    r=read(PRIOR/'native-terminal-repeat-reviewed.json')
    assert len(r['repeatAudits'])==2 and all(f['restored'] and f['inputExact'] and f['earlierExact'] and f['producerExact'] for f in r['repeatAudits'])
    assert all(s['exact'] for f in r['frames'] for s in f['stages'])
    h=read(PRIOR/'native-hdr-report.json');assert h['coverage'] and not h['complete']
    bad=[s for f in h['frames'] for s in f['stages'] if not s['exact']]
    assert len(bad)==1 and bad[0]['stage']=='bloom_vertical'
    files=[PRIOR/n for n in ('native-terminal-repeat-reviewed.json','native-hdr-report.json','scene-job.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v248-bloom-evidence.json',dict(complete=False,terminalLocalExact=True,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-hdr-repeat-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_hdr_repeat.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-hdr-repeat-tests.json',dict(passed=True,testCases=15))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'bloom-chain-{device}.json')['nativeHDRRepeatTested']
    assert read(BASE/'native-hdr-repeat-tests.json')==dict(passed=True,testCases=15)
    proof=BASE/'v248-bloom-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    source=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWNativeScreenAudit.h'
    snapshot=BASE/'source-snapshots'/source.name;shutil.copyfile(source,snapshot)
    result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_hdr_repeat.py'),proof,BASE/'native-hdr-repeat-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V249 verified: eight HDR/bloom repeat, input and state audits; strict comparisons retained.')


def expected_hdr(folder):
    result=hdr.expected(folder)
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={};targets={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame');event=r.get('event')
            if event=='state':states[r['id']]=r
            elif event=='resource':resources[r['id']]=r
            elif event=='native_targets':targets[key]={s['resource']:(s['kind'],s['target']) for s in r['slots']}
            elif event=='command' and key in result:
                s=states[r['state']];code=(s.get('ps') or {}).get('sha256')
                names=[n for n,(h,_,_) in hdr.PROGRAMS.items() if h==code]
                if not names:continue
                _,target=targets[key][s['outputs'][0]['resource']]
                name=next(n for n in names if target in hdr.PROGRAMS[n][1]);inputs=[];seen=set()
                for b in s['ps']['bindings']:
                    if b['type']!=2:continue
                    rid=b['view']['resource']
                    if rid in seen:continue
                    seen.add(rid);d=resources[rid]
                    for eye in range(2 if d['width']%2 else 1):
                        inputs.append(dict(width=d['width'],height=d['height'],format=d['format'],eye=eye))
                result[key][name]['repeatInputs']=inputs
    return result


def accept_terminal(prior,rows,expected):
    # previous.accept traverses rows more than once. Do not exhaust a live
    # events() iterator in its base pass and silently lose the repeat events.
    return previous.accept(prior,list(rows),expected)


def accept_hdr(prior,rows,expected):
    rows=list(rows);result=hdr.accept(prior,rows,expected)
    found={(run,r.get('frame')):r for run,r in rows if r.get('event')=='native_hdr_batch_end'}
    audits=[];coverage=result['coverage'];strict=result['complete']
    for key,expected_stages in sorted(expected.items()):
        audit=found.get(key,{}).get('repeat',{});stages=audit.get('stages',[])
        by_name={s.get('stage'):s for s in stages};total=0
        valid=(len(stages)==len(expected_stages)==8 and set(by_name)==set(expected_stages) and
            audit.get('failed') is False and audit.get('unfinished') is False and audit.get('referenceUsedByProduction') is False and
            audit.get('readbackBudget')==2*1024**3)
        details=[]
        for name,e in expected_stages.items():
            s=by_name.get(name,{});states=s.get('states',{});checks=[states.get(n,{}) for n in STATE_CHECKS]
            state_available=(states.get('initial',{}).get('available') is True and states.get('validated',{}).get('available') is True and
                all(c.get('available') is True and isinstance(c.get('differences'),list) for c in checks))
            restored=state_available and all(c.get('identical') is True and c['differences']==[] for c in checks)
            inputs=s.get('inputs',{});pixels=inputs.get('results',[]);want=e.get('repeatInputs',[])
            desc=lambda rr:sorted((r.get('width'),r.get('height'),r.get('format'),r.get('eye')) for r in rr)
            inputs_available=inputs.get('available') is True and inputs.get('stage')==name and len(pixels)==len(want)>0 and desc(pixels)==desc(want)
            inputs_exact=inputs_available and previous.exact_pixels(pixels) and all(r.get('revision')==r.get('earlierRevision') for r in pixels)
            earlier=s.get('earlierReference',[]);repeat=s.get('results',[]);repeat=repeat[0] if len(repeat)==1 else {}
            produced=repeat.get('results',[])
            pair=lambda v:len(v)==2 and {(r.get('eye'),r.get('output')) for r in v}=={(0,0),(1,0)}
            draws=(repeat.get('stage')==name and repeat.get('draws')==1 and repeat.get('referenceDraws')==2 and repeat.get('dispatches')==0 and
                repeat.get('captured') is True and repeat.get('programs')==e['programs'] and pair(earlier) and pair(produced))
            report=s.get('report',{});need=8*((e['width']+1)//2)*e['height']*e['bytesPerPixel']+sum(2*i['width']*i['height']*4 for i in want)
            budget=min(1024**3,2*1024**3-total)
            ok=(report.get('failure')=='' and report.get('diagnostic') is True and report.get('nativeColorSeeds')==0 and
                report.get('referenceUsedByProduction') is False and report.get('ownedStencilCopies')==report.get('depthCopies')==0 and
                report.get('readbackBytes')==need<=report.get('readbackBudget',0)==budget and 0<report.get('allocatedBytes',0)<=report.get('memoryBudget',0))
            total+=need
            stage_valid=state_available and inputs_available and draws and ok
            stage_exact=stage_valid and restored and inputs_exact and previous.exact_pixels(earlier) and previous.exact_pixels(produced)
            valid &= stage_valid;strict &= stage_exact
            details.append(dict(stage=name,coverage=bool(stage_valid),exact=bool(stage_exact),restored=bool(restored),inputExact=bool(inputs_exact),evidence=s))
        valid &= audit.get('readbackBytes')==total<=2*1024**3
        coverage &= valid;audits.append(dict(run=key[0],frame=key[1],coverage=bool(valid),stages=details))
    result.update(complete=bool(strict and coverage),coverage=bool(coverage),repeatAudits=audits)
    result['note']='All HDR/bloom original-repeat and exact-input controls, with graphics-state restoration. Readbacks synchronize the audit. No numeric tolerance or native-difference waiver.'
    return result


def collect():
    configure();previous.collect();rows=list(events(BASE))
    earlier=read(BASE/'native-hdr-report.json')
    if earlier.get('failures'):
        failure=dict(complete=False,coverage=False,failures=earlier['failures'],wholePipelineReady=False,performanceMeasured=False)
        for name in ('native-hdr-repeat-report.json','native-terminal-repeat-reviewed.json','native-screen-repeat-report.json'):
            write(BASE/name,failure)
        print('V249 capture aborted; failure retained without partial acceptance.')
        return
    h=accept_hdr(read(BASE/'native-volumetric-report.json'),rows,expected_hdr(BASE))
    t=accept_terminal(read(BASE/'native-hdr-report.json'),rows,previous.expected(BASE))
    write(BASE/'native-hdr-repeat-report.json',h);write(BASE/'native-terminal-repeat-reviewed.json',t)
    summary=dict(complete=bool(h['complete'] and t['complete']),hdrComplete=h['complete'],terminalComplete=t['complete'],
        wholePipelineReady=False,performanceMeasured=False)
    write(BASE/'native-screen-repeat-report.json',summary);print('V249 screen audit:',summary)


def deploy():
    configure();previous.deploy();print('V249 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
