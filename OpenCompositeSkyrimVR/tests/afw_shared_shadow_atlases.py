"""V234: share raster and screen-space shadow atlases across disjoint eye work."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_shared_depth_snapshots as previous
from afw_menu_ui import engine_module
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v234-shared-shadow-atlases'
PRIOR=BASE.parent/'v233-shared-depth-snapshots'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
EVENTS={'mask':'native_shadow_mask_end','screen':'native_screen_shadows_end'}


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=234;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeShadowMask.h','AFWNativeScreenShadows.h','AFWNativeCoordinateDepth.h',
        'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V234 shared private raster and R8 screen-shadow atlases; unchanged shaders, per-eye work and producer/consumer ordering'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('shared-depth-snapshots-report.json','owned-depth-atlas-report.json',
        'shared-material-atlas-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:3])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v233-shadow-reference.json',dict(complete=True,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'shadow-atlas-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_shared_shadow_atlases.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'shadow-atlas-collector-tests.json',dict(passed=True,testCases=10))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['sharedShadowAtlasesTested']
    assert read(BASE/'shadow-atlas-collector-tests.json')==dict(passed=True,testCases=10)
    proof=BASE/'v233-shadow-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_shared_shadow_atlases.py'),
                 proof,BASE/'shadow-atlas-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V234 verified: shared shadow storage, exact fixture pixels, unchanged clear and per-eye draw/dispatch coverage.')


def census(records,run,programs):
    states={};resources={};frames={};clears={}
    for r in records:
        event=r.get('event');key=(run,r.get('frame'))
        if event=='resource':resources[r['id']]=r
        elif event=='state':states[r['id']]=r
        elif event=='native_targets':
            target=next(x['resource'] for x in r['slots'] if x['kind']==0 and x['target']==18)
            frames[key]={'mask':dict(resource=target,draws=0),'screen':dict(dispatches=[0,0])}
        elif event=='resource_operation':
            target=(r.get('view') or {}).get('resource',r.get('destination',0))
            if r['operation'] in ('ClearRenderTargetView','ClearUnorderedAccessViewFloat'):
                k=(key,target);clears[k]=clears.get(k,0)+1
        elif event=='command' and key in frames:
            s=states[r['state']];f=frames[key]
            if any(o and o['resource']==f['mask']['resource'] for o in s.get('outputs',[])):f['mask']['draws']+=1
            cs=s.get('cs') or {};code=cs.get('sha256')
            if code in programs:
                target=next(b['view']['resource'] for b in cs['bindings'] if b['type']==4 and b['slot']==0)
                assert f['screen'].get('resource',target)==target
                f['screen']['resource']=target;f['screen']['dispatches'][programs[code]]+=1
    for key,roles in frames.items():
        for role,e in roles.items():
            if 'resource' not in e:continue
            d=resources[e['resource']]
            assert d['format']==(28 if role=='mask' else 61)
            e['bytes']=d['width']*d['height']*(4 if role=='mask' else 1)
            e['clears']=clears.get((key,e['resource']),0)
    return frames


def expected_shadows(folder):
    programs={p['original']['sha256']:p['eye'] for p in read(folder/'scene-job.json')['nativeScreenShadowPrograms']}
    result={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        result.update(census((json.loads(line) for line in file.open()),file.parent.name,programs))
    return result


def accept_shadows(atlas,pipeline_complete,events,expected):
    keys={(f['run'],f['frame']) for f in atlas.get('frames',[])}
    rows={};audits={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if key not in keys:continue
        if r.get('event')=='native_screen_shadow_audit':audits.setdefault(key,[]).append(r)
        for role,event in EVENTS.items():
            if r.get('event')==event:
                group=rows.setdefault(key,{})
                duplicate |= role in group;group[role]=r
    valid=atlas.get('complete') is True and pipeline_complete and len(keys)==2 and set(rows)==keys and not duplicate
    result=[]
    for key in sorted(keys):
        roles={};passed=True
        for role in EVENTS:
            row=rows.get(key,{}).get(role,{});r=row.get('report',{});e=expected.get(key,{}).get(role,{})
            images=row.get('results',[])
            good=(r.get('sharedAtlas') is True and r.get('failure')=='' and r.get('nativeColorSeeds')==0 and
                r.get('physicalImages')==1 and r.get('allocationBytes')==e.get('bytes',-1) and
                r.get('clears',0)==r.get('clearCalls',-1)==e.get('clears',-2)>0 and
                row.get('readbackBudgetAvailable') is True and len(images)==2 and {x.get('eye') for x in images}=={0,1} and
                all(x.get('comparison',{}).get('available') is True for x in images))
            if role=='mask':
                good &= r.get('draws',0)==e.get('draws',-1)>0 and all(x.get('comparison',{}).get('changedBytes')==0 for x in images)
            else:
                dispatches=e.get('dispatches',[0,0]);a=audits.get(key,[])
                good &= r.get('dispatches')==dispatches and all(dispatches) and len(a)==sum(dispatches)
                for eye in (0,1):
                    good &= sorted(x.get('ordinal',-1) for x in a if x.get('eye')==eye)==list(range(dispatches[eye]))
                good &= all(x.get('depth',{}).get('available') is True and x['depth'].get('changedBytes')==0 for x in a)
                repeated=[x for x in a if x.get('repeats')]
                good &= len(repeated)==2 and all(x.get(n,{}).get('available') is True for x in repeated for n in ('repeatA_vs_repeatB','native_vs_repeatA'))
            passed &= good
            roles[role]=dict(passed=bool(good),allocationBytes=r.get('allocationBytes'),clearCalls=r.get('clearCalls'),
                pixelDifferences=[x.get('comparison',{}).get('changedBytes') for x in images])
        valid &= passed
        result.append(dict(run=key[0],frame=key[1],passed=bool(passed),roles=roles))
    return dict(complete=bool(valid),frames=result,performanceMeasured=False,wholePipelineReady=False,
        note='Raster mask remains byte-exact. Screen-space differences and native-repeat diagnostics remain reported; screen-space bit-exactness is not claimed.')


def collect():
    configure();previous.collect()
    result=accept_shadows(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'shared-depth-snapshots-report.json')['complete'],previous.previous.events(BASE),expected_shadows(BASE))
    write(BASE/'shared-shadow-atlases-report.json',result)
    print('V234 shared shadow atlases complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V234 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
