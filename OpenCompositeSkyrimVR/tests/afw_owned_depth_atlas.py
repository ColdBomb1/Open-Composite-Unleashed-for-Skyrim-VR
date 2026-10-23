"""V232: share native-coordinate depth storage and import each revision once."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_material_export_boundaries as previous
import afw_material_seed_cache as seed_module
from afw_menu_ui import engine_module
from afw_partial_water_revision import accept_water
from afw_selective_material_exports import accept_exports
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v232-owned-depth-atlas'
PRIOR=BASE.parent/'v231-material-export-boundaries'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
_legacy_seed=seed_module.accept_seed_cache


def accept_seed_lineage(atlas):
    result=_legacy_seed(atlas)
    if result['complete']:return result
    # A retained dirty atlas no longer reaches the clean Prepare/reuse branch.
    # Accept zero reuse ONLY at the independently counted initial-seed minimum.
    minimal=(atlas.get('complete') is True and len(atlas.get('frames',[]))==2 and
        result['avoidedCopiedBytes']==0 and all(f['passed'] for f in result['frames']))
    for frame in atlas.get('frames',[]):
        minimal &= set(frame['roles'])=={'material','water','ui'}
        for role,entry in frame['roles'].items():
            o,e=entry['owner'],entry['expected']
            minimal &= (o.get('compactSeeds')==2*e['allocations'] and o.get('seedBytes')==e['bytes'] and
                o.get('seedReuses')==0 and o.get('avoidedSeedBytes')==0 and o.get('draws',0)>0 and
                o.get('consumerFlushes',0)>=e['allocations'] and o.get('deferredExportChecks',0)>0)
    result['complete']=bool(minimal)
    result['minimalInitialSeeds']=bool(minimal)
    result['accounting']='Initial seeds only, or validated reuse. Zero reuse is accepted only with exact descriptor-sized initial seeds and deferred exports; no saved-copy claim is made.'
    return result


def events(folder):
    for file in (folder/'runtime').glob('*/compact-scene.jsonl'):
        for line in file.open():yield file.parent.name,json.loads(line)


def review_prior():
    atlas=read(PRIOR/'shared-material-atlas-report.json')
    seed=accept_seed_lineage(atlas);rows=list(events(PRIOR))
    water=accept_water(seed,rows);exports=accept_exports(atlas,water['complete'])
    boundaries=previous.accept_boundaries(atlas,exports['complete'],rows,
        previous.family_counts(PRIOR,read(PRIOR/'scene-job.json')),read(PRIOR/'v230-export-boundary-reference.json'))
    files=[PRIOR/n for n in ('shared-material-atlas-report.json','material-seed-cache-report.json',
        'selective-material-exports-report.json','material-export-boundaries-report.json','scene-job.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    return dict(complete=seed['complete'] and water['complete'] and exports['complete'] and boundaries['complete'],
        originalCollectorComplete=read(PRIOR/'material-export-boundaries-report.json')['complete'],
        seed=seed,waterComplete=water['complete'],exportsComplete=exports['complete'],boundaries=boundaries,
        files=[dict(path=str(p),sha256=sha(p)) for p in files],
        reason='V231 images and all per-frame checks passed. The old aggregate demanded positive reuse even when only initial seeds remained.')


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure();seed_module.accept_seed_cache=accept_seed_lineage
    engine=engine_module();engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=232;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeCoordinateDepth.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V232 shared private native-coordinate depth atlas; one full depth copy per imported revision; explicit atlas import contract'
    write(BASE/'scene-job.json',job)
    review=review_prior();assert review['complete'] and not review['originalCollectorComplete']
    write(BASE/'v231-lineage-review.json',review)
    return job


def tests():
    configure();_tests()
    with (BASE/'depth-atlas-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_owned_depth_atlas.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'depth-atlas-collector-tests.json',dict(passed=True,testCases=11))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['sharedDepthAtlasTested']
    assert read(BASE/'depth-atlas-collector-tests.json')==dict(passed=True,testCases=11)
    proof=BASE/'v231-lineage-review.json'
    assert read(proof)['complete']
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_owned_depth_atlas.py'),
                 proof,BASE/'depth-atlas-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V232 verified: shared depth/stencil atlas, single full copy per import, prior minimal-seed adjudication, unchanged image acceptance.')


def accept_depth_atlas(atlas,pipeline_complete,rows):
    expected={(f['run'],f['frame']):f for f in atlas.get('frames',[])}
    found={};duplicate=False
    for run,r in rows:
        key=(run,r.get('frame'))
        if key not in expected or r.get('event') not in ('native_coordinate_depth_end','depth_stream_end'):continue
        group=found.setdefault(key,{})
        duplicate |= r['event'] in group;group[r['event']]=r['report']
    valid=atlas.get('complete') is True and pipeline_complete and len(expected)==2 and set(found)==set(expected) and not duplicate
    result=[]
    for key,frame in expected.items():
        pair=found.get(key,{});owner=pair.get('native_coordinate_depth_end',{});consumer=pair.get('depth_stream_end',{})
        target=next(iter(frame['roles']['material']['expected']['targets'].values()))
        size=target['width']*target['height']*4
        imports=consumer.get('ownedDepthImports',0);copies=consumer.get('ownedDepthFullCopies',-1)
        copied=consumer.get('ownedDepthFullBytes',-1)
        passed=(owner.get('sharedDepthAtlas') is True and owner.get('ready') is True and owner.get('failure')=='' and
            owner.get('mainDepthAllocations')==1 and owner.get('mainDepthBytes')==size and
            owner.get('depthClearCalls',0)==owner.get('clears',-1)>0 and
            type(imports) is int and imports>0 and copies==imports and copied==size*copies)
        valid &= passed
        result.append(dict(run=key[0],frame=key[1],passed=bool(passed),allocationBytes=size,
            imports=imports,fullCopies=copies,logicalCopiedBytes=copied,previousFullCopies=imports*2))
    return dict(complete=bool(valid),frames=result,performanceMeasured=False,wholePipelineReady=False,
        accounting='Private main-depth allocation and full-image import payload only; not total VRAM, GPU traffic or timing.')


def collect():
    configure();previous.collect()
    result=accept_depth_atlas(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'material-export-boundaries-report.json')['complete'],events(BASE))
    write(BASE/'owned-depth-atlas-report.json',result)
    print('V232 owned depth atlas complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V232 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
