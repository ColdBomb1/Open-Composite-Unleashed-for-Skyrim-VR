"""V237: direct read-only root depth and depth-test-scoped geometry synchronization."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_depth_copy_batch as previous
from afw_depth_write_revisions import UI, WATER
from afw_menu_ui import engine_module
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v237-readonly-depth-batch'
PRIOR=BASE.parent/'v236-depth-copy-batch'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=237;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeDepthInputs.h','AFWNativeCoordinateDepth.h',
        'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V237 batch: qualified read-only shadow consumers borrow owned root depth; raster depth synchronization requires enabled depth or stencil tests'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('depth-copy-batch-report.json','depth-write-revisions-report.json',
        'shared-shadow-atlases-report.json','shared-depth-snapshots-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:-1])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v236-readonly-reference.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'readonly-depth-batch-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_readonly_depth_batch.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'readonly-depth-batch-tests.json',dict(passed=True,testCases=12))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['readonlyDepthBorrowTested'] and r['geometrySyncScopeTested']
    assert read(BASE/'readonly-depth-batch-tests.json')==dict(passed=True,testCases=12)
    proof=BASE/'v236-readonly-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_readonly_depth_batch.py'),
                 proof,BASE/'readonly-depth-batch-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V237 verified: direct read-only depth, preserved snapshots, disabled-test synchronization scope and exact pixels.')


def census(records,run,screen_programs):
    states={};frames={}
    for r in records:
        event=r.get('event');key=(run,r.get('frame'))
        if event=='state':states[r['id']]=r
        elif event=='native_targets':
            ids={(x['kind'],x['target']):x['resource'] for x in r['slots']}
            frames[key]=dict(root=ids[1,0],mask=ids[0,18],ui=ids[0,14],borrowedRootReads=0,geometrySyncBypassed=0)
        elif event=='command' and key in frames:
            f=frames[key];s=states[r['state']];cs=s.get('cs') or {}
            if cs.get('sha256') in screen_programs:
                if any(b.get('slot')==0 and (b.get('view') or {}).get('resource')==f['root'] for b in cs['bindings']):
                    f['borrowedRootReads']+=1
            if s.get('kind')!='raster' or (s.get('depth') or {}).get('resource')!=f['root']:continue
            outputs=[o['resource'] if o else None for o in s['outputs']]
            instanced=r['kind'] in (2,3)
            shadow=instanced and f['mask'] in outputs
            if shadow:
                f['borrowedRootReads']+=sum((b.get('view') or {}).get('resource')==f['root'] for b in (s.get('ps') or {}).get('bindings',[]))
            pair=tuple((s.get(stage) or {}).get('sha256') for stage in ('vs','ps'))
            material=instanced and len(outputs)==8 and all(outputs)
            water=instanced and pair==WATER and all(outputs[:2]) and not any(outputs[2:])
            ui=instanced and pair==UI and outputs[0]==f['ui'] and not any(outputs[1:])
            ds=s['depthStencil']
            if not (material or water or ui or shadow) and not ds['depthEnabled'] and not ds['stencilEnabled']:
                f['geometrySyncBypassed']+=1
    return {k:{n:f[n] for n in ('borrowedRootReads','geometrySyncBypassed')} for k,f in frames.items()}


def expected_reads(folder):
    programs={p['original']['sha256'] for p in read(folder/'scene-job.json')['nativeScreenShadowPrograms']}
    result={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        result.update(census((json.loads(line) for line in file.open()),file.parent.name,programs))
    return result


def accept_readonly(atlas,pipeline_complete,events,expected):
    keys={(f['run'],f['frame']) for f in atlas.get('frames',[])}
    depths={};routes={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if key not in keys:continue
        dest=depths if r.get('event')=='native_coordinate_depth_end' else routes if r.get('event')=='native_geometry_route_end' else None
        if dest is not None:
            duplicate |= key in dest;dest[key]=r['report']
    valid=atlas.get('complete') is True and pipeline_complete and len(keys)==2 and set(depths)==set(routes)==keys and not duplicate
    result=[]
    for key in sorted(keys):
        s=depths.get(key,{}).get('materialDepthInputs',{});r=routes.get(key,{});e=expected.get(key,{})
        direct=(s.get('rootReadPolicy')=='qualified_readonly_borrow' and s.get('borrowedRootReads')==e.get('borrowedRootReads',-1)>0 and
            s.get('failure')=='' and s.get('nativeDepthImports')==0 and s.get('pendingCopies')==0)
        scoped=(r.get('geometrySyncPolicy')=='enabled_depth_or_stencil_tests' and
            r.get('geometrySyncBypassed')==e.get('geometrySyncBypassed',-1)>0)
        valid &= direct and scoped
        result.append(dict(run=key[0],frame=key[1],directReadPassed=bool(direct),syncScopePassed=bool(scoped),
            borrowedRootReads=s.get('borrowedRootReads'),snapshotImages=s.get('physicalImages'),
            snapshotAllocationBytes=s.get('allocationBytes'),snapshotTextureCopies=s.get('textureCopies'),
            rootSnapshotRefreshes=s.get('rootRefreshes'),geometrySyncBypassed=r.get('geometrySyncBypassed'),
            geometryDepthImports=r.get('geometryDepthImports')))
    return dict(complete=bool(valid),frames=result,performanceMeasured=False,wholePipelineReady=False,
        note='Both changes checked separately against native command metadata. Borrowed reads and bypassed requests are not measured GPU-time savings.')


def collect():
    configure();previous.collect()
    result=accept_readonly(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'depth-copy-batch-report.json')['complete'],previous.previous.previous.previous.previous.events(BASE),expected_reads(BASE))
    write(BASE/'readonly-depth-batch-report.json',result)
    print('V237 read-only depth batch complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V237 batch armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
