"""V248: strict terminal controls plus tone-map repeat and state attribution."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_terminal_batch as previous
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v248-native-terminal-repeat'
PRIOR=BASE.parent/'v247-native-terminal-batch'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
STATE_CHECKS=('afterControl','afterValidation','afterProducer','afterRepeat')


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=248;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeTerminalSampling'}
    engine.CHANGED={'AFWNativeScreenPass.h','AFWNativeRasterStateAudit.h','AFWCompactDepthStream.h',
        'AFWNativeTerminalTests.h','AFWCompactHDRTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V248 repeats original tone mapping before output publication, audits identical owned inputs and actual graphics state/constant bytes, while retaining strict terminal and upstream comparisons'
    write(BASE/'scene-job.json',job)
    report=PRIOR/'native-terminal-report.json';r=read(report)
    assert r['coverage'] and not r['complete']
    failures=[s for f in r['frames'] for s in f['stages'] if not s['exact']]
    assert len(failures)==1 and failures[0]['stage']=='tonemap'
    assert sum(v['comparison']['changedBytes'] for v in failures[0]['comparisons'])==1
    files=[report,PRIOR/'scene-job.json']
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v247-discrepancy-evidence.json',dict(complete=False,coverage=True,changedBytes=1,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'native-terminal-repeat-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_native_terminal_repeat.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'native-terminal-repeat-tests.json',dict(passed=True,testCases=13))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'bloom-chain-{device}.json')['nativeTerminalRepeatTested']
    assert read(BASE/'native-terminal-repeat-tests.json')==dict(passed=True,testCases=13)
    proof=BASE/'v247-discrepancy-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    source=ROOT/'OpenCompositeInput- Skyrim SKSE/OpenCompositeInput/src/AFWNativeRasterStateAudit.h'
    snapshot=BASE/'source-snapshots'/source.name;shutil.copyfile(source,snapshot)
    result['sourceFiles'].append(dict(path=str(source),snapshot=str(snapshot),sha256=sha(source)))
    for path in (Path(__file__),Path(__file__).with_name('test_afw_native_terminal_repeat.py'),proof,BASE/'native-terminal-repeat-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V248 verified: strict terminal controls, repeated tone map, state and owned-input comparisons.')


def expected(folder):
    result=previous.expected(folder)
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};resources={}
        for line in path.open():
            r=json.loads(line);key=path.parent.name,r.get('frame')
            if r.get('event')=='state':states[r['id']]=r
            elif r.get('event')=='resource':resources[r['id']]=r
            elif r.get('event')=='command' and key in result:
                s=states[r['state']]
                if (s.get('ps') or {}).get('sha256')!=previous.PROGRAMS['tonemap'][0]:continue
                inputs=[]
                for b in s['ps']['bindings']:
                    if b['type']!=2:continue
                    d=resources[b['view']['resource']]
                    for eye in range(2 if d['width']%2 else 1):
                        inputs.append(dict(width=d['width'],height=d['height'],format=d['format'],eye=eye))
                result[key]['tonemap']['repeatInputs']=inputs
    return result


def exact_pixels(rows):
    return all(v.get('available') is True and v.get('comparison',{}).get('available') is True and
        v['comparison'].get('changedBytes')==0 for v in rows)


def accept(prior,rows,expected):
    result=previous.accept(prior,rows,expected)
    found={(run,r.get('frame')):r for run,r in rows if r.get('event')=='native_terminal_batch_end'}
    audits=[];covered=result['coverage'];all_exact=True
    for key,e in sorted(expected.items()):
        r=found.get(key,{}).get('repeat',{});s=r.get('states',{});p=r.get('report',{});stages=r.get('results',[])
        checks=[s.get(k,{}) for k in STATE_CHECKS]
        state_coverage=(s.get('initial',{}).get('available') is True and s.get('validated',{}).get('available') is True and
            all(v.get('available') is True and isinstance(v.get('differences'),list) for v in checks))
        restored=state_coverage and all(v.get('identical') is True and v['differences']==[] for v in checks)
        tone=e['tonemap'];inputs=r.get('inputs',{});ir=inputs.get('results',[]);wanted=tone.get('repeatInputs',[])
        descriptors=lambda values:sorted((v.get('width'),v.get('height'),v.get('format'),v.get('eye')) for v in values)
        input_coverage=inputs.get('available') is True and inputs.get('stage')=='tonemap' and len(ir)==len(wanted)>0 and descriptors(ir)==descriptors(wanted)
        input_exact=input_coverage and exact_pixels(ir) and all(v.get('revision')==v.get('earlierRevision') for v in ir)
        earlier=r.get('earlierReference',[])
        pixel_shape=lambda v:len(v)==2 and {(x.get('eye'),x.get('output')) for x in v}=={(0,0),(1,0)}
        repeat=stages[0] if len(stages)==1 else {};pixels=repeat.get('results',[])
        repeat_coverage=(repeat.get('stage')=='tonemap' and repeat.get('captured') is True and repeat.get('draws')==1 and
            repeat.get('referenceDraws')==2 and repeat.get('dispatches')==0 and repeat.get('programs')==tone['programs'] and pixel_shape(pixels) and pixel_shape(earlier))
        report_ok=(p.get('failure')=='' and p.get('diagnostic') is True and p.get('referenceUsedByProduction') is False and
            p.get('nativeColorSeeds')==0 and p.get('ownedStencilCopies')==1 and p.get('ownedStencilCopyBytes')==tone['width']*tone['height']*4 and
            0<p.get('readbackBytes',0)<=p.get('readbackBudget',0) and 0<p.get('allocatedBytes',0)<=p.get('memoryBudget',0))
        valid=state_coverage and input_coverage and repeat_coverage and report_ok
        strict=valid and restored and input_exact and exact_pixels(earlier) and exact_pixels(pixels)
        covered &= valid;all_exact &= strict
        audits.append(dict(run=key[0],frame=key[1],coverage=bool(valid),restored=bool(restored),inputExact=bool(input_exact),
            earlierExact=pixel_shape(earlier) and exact_pixels(earlier),producerExact=pixel_shape(pixels) and exact_pixels(pixels),evidence=r))
    result.update(complete=bool(result['complete'] and covered and all_exact),coverage=bool(covered),repeatExact=bool(covered and all_exact),repeatAudits=audits)
    result['note']='Strict terminal and repeat comparisons. State or repeated-original differences are reported, never converted into an acceptance tolerance. Actual-native residuals remain separate. Constant readbacks synchronize this diagnostic; equality alone cannot rule out timing-sensitive behavior outside it.'
    return result


def collect():
    configure();previous.collect()
    prior=read(BASE/'native-hdr-report.json')
    if prior.get('failures'):
        result=dict(complete=False,coverage=False,repeatExact=False,repeatAudits=[],failures=prior['failures'],wholePipelineReady=False,performanceMeasured=False)
    else:result=accept(prior,events(BASE),expected(BASE))
    write(BASE/'native-terminal-repeat-report.json',result)
    print('V248 strict terminal/repeat result:',result['complete'])


def deploy():
    configure();previous.deploy();print('V248 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
