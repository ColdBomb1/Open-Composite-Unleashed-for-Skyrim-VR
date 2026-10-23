"""V235: retain depth revisions across draws that cannot write depth or stencil."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_shared_shadow_atlases as previous
from afw_menu_ui import engine_module
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v235-depth-write-revisions'
PRIOR=BASE.parent/'v234-shared-shadow-atlases'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
POLICY='possible_depth_or_stencil_write'
WATER=('940d4fb12c7dd44f0d25559e2ed9dae6b955006ae2ec67ce77b7bb7ee07161b2',
       '8e5fe02e6f0681456c22a70cfbc0678f94fa36220d19c932a97664de99738c9a')
UI=('d73502ad118c3187fc70c603be4047566c30113dff71ee3d711a5d43a2db657d',
    'a8d064f5f45aee1f8366327329cb62b72472279e67d3385115869806b773f309')


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=235;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeCoordinateDepth.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V235 depth revisions advance only for clears and possible private depth/stencil writes; read-only material and UI draws retain cached depth copies'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('shared-shadow-atlases-report.json','shared-depth-snapshots-report.json',
        'owned-depth-atlas-report.json','shared-material-atlas-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:-1])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v234-depth-reference.json',dict(complete=True,
        files=[dict(path=str(p),sha256=sha(p)) for p in files],
        census=[dict(run=k[0],frame=k[1],**v) for k,v in expected_revisions(PRIOR).items()]))
    return job


def tests():
    configure();_tests()
    with (BASE/'depth-revision-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_depth_write_revisions.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'depth-revision-collector-tests.json',dict(passed=True,testCases=12))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['depthWriteRevisionsTested']
    assert read(BASE/'depth-revision-collector-tests.json')==dict(passed=True,testCases=12)
    proof=BASE/'v234-depth-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_depth_write_revisions.py'),
                 proof,BASE/'depth-revision-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V235 verified: read-only depth cache reuse, depth/stencil write invalidation, clear invalidation and exact sampled pixels.')


def may_write(ds):
    # The private DSV is writable: deliberately ignore original view flags.
    depth=ds['depthEnabled'] and ds['depthWriteMask']!=0
    stencil=ds['stencilEnabled'] and ds['stencilWriteMask']!=0 and any(
        op!=1 for face in ('frontOperations','backOperations') for op in ds[face])
    return bool(depth or stencil)


def census(records,run):
    states={};frames={}
    for r in records:
        event=r.get('event');key=(run,r.get('frame'))
        if event=='state':states[r['id']]=r
        elif event=='native_targets':
            ids={(s['kind'],s['target']):s['resource'] for s in r['slots']}
            frames[key]=dict(main=ids[1,0],shadow=ids[0,18],ui=ids[0,14],
                clears=0,writing=0,readOnly=0)
        elif key in frames:
            f=frames[key]
            if event=='resource_operation' and r['operation']=='ClearDepthStencilView':
                if (r.get('view') or {}).get('resource',r.get('destination',0))==f['main']:f['clears']+=1
            elif event=='command' and r['kind'] in (2,3):
                s=states[r['state']]
                if s.get('kind')!='raster' or (s.get('depth') or {}).get('resource')!=f['main']:continue
                outputs=[o['resource'] if o else None for o in s['outputs']]
                if f['shadow'] in outputs:continue
                writes=may_write(s['depthStencil'])
                pair=tuple((s.get(stage) or {}).get('sha256') for stage in ('vs','ps'))
                material=all(outputs) and len(outputs)==8
                water=pair==WATER and all(outputs[:2]) and not any(outputs[2:])
                ui=pair==UI and outputs[0]==f['ui'] and not any(outputs[1:])
                if writes or material or water or ui:f['writing' if writes else 'readOnly']+=1
    return {k:{n:v for n,v in f.items() if n not in ('main','shadow','ui')} for k,f in frames.items()}


def expected_revisions(folder):
    result={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        result.update(census((json.loads(line) for line in file.open()),file.parent.name))
    return result


def accept_revisions(atlas,pipeline_complete,events,expected):
    keys={(f['run'],f['frame']) for f in atlas.get('frames',[])}
    rows={};copies={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if key not in keys:continue
        if r.get('event')=='native_coordinate_depth_end':
            duplicate |= key in rows;rows[key]=r
        elif r.get('event')=='depth_stream_end':
            duplicate |= key in copies;copies[key]=r['report']
    valid=atlas.get('complete') is True and pipeline_complete and len(keys)==2 and set(rows)==set(copies)==keys and not duplicate
    result=[]
    for key in sorted(keys):
        row=rows.get(key,{});r=row.get('report',{});e=expected.get(key,{})
        writes=e.get('writing',-1);readonly=e.get('readOnly',-1);clears=e.get('clears',-1)
        images=row.get('results',[]);stream=copies.get(key,{})
        passed=(writes>0 and readonly>0 and clears>0 and r.get('ready') is True and r.get('failure')=='' and
            r.get('depthRevisionPolicy')==POLICY and r.get('nativeDepthImports')==0 and
            r.get('depthWritingDraws')==writes and r.get('depthReadOnlyDraws')==readonly and
            r.get('draws')==writes+readonly and r.get('clears')==clears and
            r.get('depthRevision')==((clears<<32)|writes) and row.get('readbackBudgetAvailable') is True and
            len(images)==2 and {x.get('eye') for x in images}=={0,1} and
            all(x.get('comparison',{}).get('available') is True and x['comparison'].get('changedBytes')==0 for x in images) and
            stream.get('ownedDepthImports',0)>0 and stream.get('ownedDepthFullCopies')==stream.get('ownedDepthImports'))
        valid &= passed
        result.append(dict(run=key[0],frame=key[1],passed=bool(passed),writingDraws=writes,
            readOnlyDraws=readonly,clears=clears,depthRevision=r.get('depthRevision'),
            sampledDepthImports=stream.get('ownedDepthImports'),fullDepthCopies=stream.get('ownedDepthFullCopies'),
            fullDepthCopyBytes=stream.get('ownedDepthFullBytes'),snapshots=r.get('materialDepthInputs',{})))
    return dict(complete=bool(valid),frames=result,performanceMeasured=False,wholePipelineReady=False,
        note='Read-only draws no longer invalidate depth. Copy counts are measured independently; omitted invalidations are not a GPU-time savings claim.')


def collect():
    configure();previous.collect()
    result=accept_revisions(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'shared-shadow-atlases-report.json')['complete'],previous.previous.previous.events(BASE),expected_revisions(BASE))
    write(BASE/'depth-write-revisions-report.json',result)
    print('V235 depth write revisions complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V235 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
