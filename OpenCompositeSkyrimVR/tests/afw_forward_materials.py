"""V238: own three-output forward materials in the native raster domain."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_readonly_depth_batch as previous
import afw_depth_write_revisions as revisions
from afw_menu_ui import engine_module
from afw_owned_depth_atlas import events
from afw_shared_material_atlas import PIXEL_BYTES
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v238-forward-materials'
PRIOR=BASE.parent/'v237-readonly-depth-batch'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
_revisions,_reads=revisions.expected_revisions,previous.expected_reads


def census(records,run):
    resources={};states={};frames={}
    for r in records:
        event=r.get('event');key=(run,r.get('frame'))
        if event=='resource':resources[r['id']]=r
        elif event=='state':states[r['id']]=r
        elif event=='native_targets':
            ids={(s['kind'],s['target']):s['resource'] for s in r['slots']}
            if any((0,i) not in ids for i in (1,85,3)):continue
            frames[key]=dict(root=ids[1,0],targets=[ids[0,i] for i in (1,85,3)],draws=0,
                readOnly=0,writing=0,instances=0,programs={},depthBindings={},issues=[],
                bypassed=0,velocityClears=0,bytes=0)
        elif key in frames:
            f=frames[key]
            if event=='resource_operation' and r.get('operation')=='ClearRenderTargetView' and (r.get('view') or {}).get('resource')==f['targets'][1]:
                f['velocityClears']+=1
            if event!='command':continue
            s=states[r['state']];out=[o['resource'] if o else None for o in s.get('outputs',[])]
            if s.get('kind')!='raster' or r.get('kind') not in (2,3) or (s.get('depth') or {}).get('resource')!=f['root']:continue
            if out!=f['targets']+[None]*5:continue
            if not f['velocityClears']:f['issues'].append('velocity_read_before_clear')
            count=r.get('instances',0)
            if count<2 or count%2:f['issues'].append('invalid_stereo_instances')
            f['instances']+=count;f['draws']+=1
            ps=(s.get('ps') or {}).get('sha256','');f['programs'][ps]=f['programs'].get(ps,0)+1
            ds=s['depthStencil'];f['writing' if revisions.may_write(ds) else 'readOnly']+=1
            if not ds['depthEnabled'] and not ds['stencilEnabled']:f['bypassed']+=1
            root=resources.get(f['targets'][0],{})
            for b in (s.get('ps') or {}).get('bindings',[]):
                d=resources.get((b.get('view') or {}).get('resource'),{})
                if d.get('width')==root.get('width') and d.get('height')==root.get('height') and d:
                    if d.get('format')!=44:f['issues'].append('unowned_screen_input')
                    else:
                        label=f"{ps}:{b['slot']}";f['depthBindings'][label]=f['depthBindings'].get(label,0)+1
    for f in frames.values():
        for target in f.pop('targets'):
            d=resources.get(target,{})
            if (d.get('kind')!=3 or d.get('mips')!=1 or d.get('arraySize')!=1 or d.get('samples')!=1 or
                d.get('quality')!=0 or d.get('format') not in PIXEL_BYTES):f['issues'].append('invalid_output_descriptor')
            f['bytes']+=d.get('width',0)*d.get('height',0)*PIXEL_BYTES.get(d.get('format'),0)
        f.pop('root')
    return frames


def expected_forward(folder):
    result={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        result.update(census((json.loads(line) for line in file.open()),file.parent.name))
    return result


def expected_revisions(folder):
    result=_revisions(folder)
    for k,f in expected_forward(folder).items():
        # Writing forward draws already ran in the old depth-only fallback.
        # Read-only forward draws now have a color output and execute too.
        if k in result:result[k]['readOnly']+=f['readOnly']
    return result


def expected_reads(folder):
    result=_reads(folder)
    for k,f in expected_forward(folder).items():
        if k in result:result[k]['geometrySyncBypassed']-=f['bypassed']
    return result


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    revisions.expected_revisions=expected_revisions;previous.expected_reads=expected_reads
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=238;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES={'nativeForwardMaterials'}
    engine.CHANGED={'AFWNativeCoordinateDepth.h','AFWNativeCoordinateMaterials.h',
        'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def prepare():
    configure();job=_prepare();job['nativeForwardMaterials']=True
    job['candidateDefinition']='V238 three-output forward material owner: original shaders, shared private depth, retained HDR/velocity/alpha, saved export-boundary comparisons'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/n for n in ('readonly-depth-batch-report.json','depth-write-revisions-report.json',
        'shared-material-atlas-report.json','scene-job.json')]
    assert all(read(p)['complete'] for p in files[:-1])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    write(BASE/'v237-forward-reference.json',dict(complete=True,files=[dict(path=str(p),sha256=sha(p)) for p in files],
        frames=[dict(run=k[0],frame=k[1],**v) for k,v in expected_forward(PRIOR).items()]))
    return job


def tests():
    configure();_tests()
    with (BASE/'forward-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_forward_materials.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'forward-collector-tests.json',dict(passed=True,testCases=14))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['nativeForwardMaterialsTested']
        assert read(BASE/f'manifest-{device}.json')['nativeForwardPolicyTested']
    assert read(BASE/'forward-collector-tests.json')==dict(passed=True,testCases=14)
    assert read(BASE/'scene-job.json')['nativeForwardMaterials'] is True
    proof=BASE/'v237-forward-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_forward_materials.py'),proof,BASE/'forward-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V238 verified: forward attachment identity, original shaders, blend/scissor preservation, owned copied depth, exact saved export audits.')


def accept_forward(atlas,pipeline_complete,rows,expected):
    keys={(f['run'],f['frame']) for f in atlas.get('frames',[])}
    owners={};depths={};duplicate=False
    for run,r in rows:
        key=(run,r.get('frame'))
        if key not in keys:continue
        dest=owners if r.get('event')=='native_forward_materials_end' else depths if r.get('event')=='native_coordinate_depth_end' else None
        if dest is not None:duplicate |= key in dest;dest[key]=r
    valid=atlas.get('complete') is True and pipeline_complete and len(keys)==2 and set(owners)==set(depths)==keys and not duplicate
    result=[];audit_totals={}
    for key in sorted(keys):
        e=expected.get(key,{});r=owners.get(key,{});o=r.get('owner',{});d=depths.get(key,{}).get('report',{});draws=e.get('draws',0)
        audit_totals[key[0]]=audit_totals.get(key[0],0)+2*e.get('bytes',0)
        ownership=(not e.get('issues',['missing_census']) and draws>0 and e.get('velocityClears',0)>0 and e.get('bytes',0)>0 and
            o.get('failure')=='' and o.get('draws')==r.get('depthDraws')==d.get('forwardDraws')==draws and
            d.get('forwardPrograms')==e.get('programs') and d.get('forwardOwnedDepthInputBindings')==e.get('depthBindings') and
            d.get('forwardNativeScreenInputBindings')=={} and o.get('images')==o.get('allocationCount')==3 and
            o.get('bytes')==e.get('bytes') and o.get('nativeColorSeeds')==0 and o.get('oneCameraPerDraw') is True and
            o.get('nativePixelShaderPreserved') is True and o.get('consumerFlushes',0)>=3)
        checks=r.get('results',[])
        exact=(r.get('readbackBudgetAvailable') is True and r.get('referenceBoundary')=='last_forward_export_per_target' and
            r.get('auditReadbackBytes')==2*e.get('bytes',0) and r.get('auditReadbackTotal')==audit_totals[key[0]]<=2*1024**3 and
            len(checks)==6 and {(x.get('target'),x.get('eye')) for x in checks}=={(t,i) for t in (1,85,3) for i in (0,1)} and
            all(x.get('drawsAtCapture')==draws and x.get('comparison',{}).get('available') is True and
                x['comparison'].get('changedBytes')==0 for x in checks))
        valid &= ownership and exact
        result.append(dict(run=key[0],frame=key[1],ownershipPassed=bool(ownership),exportPixelsExact=bool(exact),
            expected=e,owner=o,auditReadbackBytes=r.get('auditReadbackBytes'),comparisons=[{k:x.get(k) for k in ('target','eye','drawsAtCapture')}|
                dict(changedBytes=x.get('comparison',{}).get('changedBytes')) for x in checks]))
    return dict(complete=bool(valid),frames=result,performanceMeasured=False,wholePipelineReady=False,
        note='Three-output forward draws leave the translated raster stream. Both reference eyes remain live; export audits are diagnostic overhead, not a performance result.')


def collect():
    configure();previous.collect()
    result=accept_forward(read(BASE/'shared-material-atlas-report.json'),read(BASE/'readonly-depth-batch-report.json')['complete'],events(BASE),expected_forward(BASE))
    write(BASE/'forward-materials-report.json',result)
    print('V238 forward material ownership complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V238 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
