"""V236: batch direct sampled-depth extraction and same-version snapshot reuse."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_depth_write_revisions as previous
import afw_shared_depth_snapshots as snapshots
from afw_menu_ui import engine_module
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v236-depth-copy-batch'
PRIOR=BASE.parent/'v235-depth-write-revisions'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
_snapshot_accept=snapshots.accept_snapshots
COPY_POLICY='same_owned_depth_revision'
EXTRACT_POLICY='shader_only_direct_extract'


def accept_reused_snapshots(atlas,depth_complete,events):
    metadata={};valid=True
    def adjusted():
        nonlocal valid
        for run,row in events:
            if row.get('event')=='native_coordinate_depth_end':
                r=row['report'].get('materialDepthInputs',{})
                reuse=r.get('reusedCopyEvents');copies=r.get('copyEvents')
                good=(r.get('copyReusePolicy')==COPY_POLICY and type(reuse) is int and type(copies) is int and 0<=reuse<=copies)
                valid &= good
                metadata[run,row['frame']]=(reuse,copies)
                if good:
                    r=dict(r,copyEvents=copies-reuse)
                    row=dict(row,report=dict(row['report'],materialDepthInputs=r))
            yield run,row
    result=_snapshot_accept(atlas,depth_complete,adjusted())
    result['complete'] &= valid
    for frame in result['frames']:
        reuse,copies=metadata.get((frame['run'],frame['frame']),(None,None))
        frame.update(reusedCopyEvents=reuse,logicalCopyEvents=copies)
    result['accounting']='Immutable depth snapshots; logical copy events retained, identical-version physical transfers omitted. Not GPU timing.'
    return result


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    snapshots.accept_snapshots=accept_reused_snapshots
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=236;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWCompactTargetRegistry.h','AFWCompactResourceMap.h',
        'AFWCompactDepthStream.h','AFWNativeDepthInputs.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V236 batch: directly extract shader-only sampled depth and reuse same-version immutable depth copies; native rendering and per-eye validation unchanged'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('depth-write-revisions-report.json','shared-shadow-atlases-report.json',
        'shared-depth-snapshots-report.json','owned-depth-atlas-report.json','shared-material-atlas-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:-1])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v235-depth-copy-reference.json',dict(complete=True,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'depth-copy-batch-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_depth_copy_batch.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'depth-copy-batch-tests.json',dict(passed=True,testCases=12))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['directSampledDepthTested'] and r['depthSnapshotReuseTested']
    assert read(BASE/'depth-copy-batch-tests.json')==dict(passed=True,testCases=12)
    proof=BASE/'v235-depth-copy-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_depth_copy_batch.py'),
                 proof,BASE/'depth-copy-batch-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V236 verified: both copy optimizations, separate shader/raster depth, immutable snapshot lifetime, exact pixels.')


def snapshot_census(records,run):
    states={};frames={};current=None
    for r in records:
        event=r.get('event')
        if event=='state':states[r['id']]=r
        elif event=='native_targets':
            root=next(s['resource'] for s in r['slots'] if s['kind']==1 and s['target']==0)
            current=dict(root=root,writing=0,clears=0,versions={},copyEvents=0,reusedCopyEvents=0)
            frames[run,r['frame']]=current
        elif current is not None and (run,r.get('frame')) in frames:
            f=frames[run,r['frame']]
            if event=='command' and r['kind'] in (2,3):
                s=states[r['state']]
                if (s.get('depth') or {}).get('resource')==f['root'] and previous.may_write(s['depthStencil']):f['writing']+=1
            elif event=='resource_operation':
                dest=(r.get('view') or {}).get('resource',r.get('destination'))
                if r['operation']=='ClearDepthStencilView' and dest==f['root']:f['clears']+=1
                if r['operation']!='CopyResource':continue
                source=r.get('source')
                if source==f['root']:version=((f['clears']<<32)|f['writing']) if f['clears'] else 0
                elif source in f['versions']:version=f['versions'][source]
                else:continue
                if version:
                    f['copyEvents']+=1
                    if f['versions'].get(dest)==version:f['reusedCopyEvents']+=1
                f['versions'][dest]=version
    return {k:{n:f[n] for n in ('copyEvents','reusedCopyEvents')} for k,f in frames.items()}


def expected_snapshots(folder):
    result={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        result.update(snapshot_census((json.loads(line) for line in file.open()),file.parent.name))
    return result


def accept_batch(atlas,pipeline_complete,events,expected):
    keys={(f['run'],f['frame']) for f in atlas.get('frames',[])}
    streams={};depths={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if key not in keys:continue
        destination=streams if r.get('event')=='depth_stream_end' else depths if r.get('event')=='native_coordinate_depth_end' else None
        if destination is not None:
            duplicate |= key in destination;destination[key]=r['report']
    valid=atlas.get('complete') is True and pipeline_complete and len(keys)==2 and set(streams)==set(depths)==keys and not duplicate
    result=[]
    for key in sorted(keys):
        s=streams.get(key,{});d=depths.get(key,{});snapshot=d.get('materialDepthInputs',{});e=expected.get(key,{})
        imports=s.get('ownedDepthImports',0);size=d.get('mainDepthBytes',0)
        reuse=snapshot.get('reusedCopyEvents',0)
        direct=(s.get('ownedDepthCopyPolicy')==EXTRACT_POLICY and imports>0 and size>0 and
            s.get('ownedDepthExtractCopies')==2*imports and s.get('ownedDepthExtractBytes')==imports*size and
            s.get('ownedDepthIntermediateCopies')==0 and s.get('ownedDepthFullCopies')==imports)
        cached=(snapshot.get('copyReusePolicy')==COPY_POLICY and reuse==e.get('reusedCopyEvents',-1)>0 and
            snapshot.get('copyEvents')==e.get('copyEvents',-1) and snapshot.get('pendingCopies')==0)
        valid &= direct and cached
        result.append(dict(run=key[0],frame=key[1],directExtractionPassed=bool(direct),snapshotReusePassed=bool(cached),
            imports=imports,extractCopies=s.get('ownedDepthExtractCopies'),reusedSnapshotCopies=reuse,
            eliminatedIntermediateCopyBytes=imports*size,eliminatedSnapshotCopyBytes=reuse*size,
            avoidedHalfBridgeAllocationBytes=size//2))
    return dict(complete=bool(valid),frames=result,wholePipelineReady=False,performanceMeasured=False,
        note='Two optimizations checked separately in one run. Logical bytes eliminated relative to identical work using the previous copy paths; not measured GPU time.')


def collect():
    configure();previous.collect()
    result=accept_batch(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'depth-write-revisions-report.json')['complete'],previous.previous.previous.previous.events(BASE),expected_snapshots(BASE))
    write(BASE/'depth-copy-batch-report.json',result)
    print('V236 depth copy batch complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V236 batch armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
