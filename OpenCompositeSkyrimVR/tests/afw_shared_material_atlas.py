"""V227: share native-address material storage without sharing camera draws."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_conditional_sss as previous
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v227-shared-material-atlas'
PRIOR=BASE.parent/'v226-conditional-sss'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify
ROLES={'material':'native_coordinate_materials_end','water':'native_water_mask_end','ui':'owned_ui_end'}
# These five retained attachments were byte-exact in both V226 menu frames.
# Keep MAIN/motion residuals as measured data; do not hide them in a tolerance.
EXACT_COLOR_TARGETS={68,70,71,72,73}
WATER_VS='940d4fb12c7dd44f0d25559e2ed9dae6b955006ae2ec67ce77b7bb7ee07161b2'
WATER_PS='8e5fe02e6f0681456c22a70cfbc0678f94fa36220d19c932a97664de99738c9a'
PIXEL_BYTES={2:16,9:8,10:8,11:8,16:8,23:4,24:4,26:4,27:4,28:4,29:4,
             34:4,39:4,41:4,44:4,49:2,53:2,54:2,56:2,60:1,61:1,62:1}


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=227;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeCoordinateMaterials.h','AFWCompactSceneTrialTests.cpp'}


def census_records(records,run):
    """Count original writers and storage from native descriptors, before replay."""
    resources={};states={};roots={};expected={}
    for r in records:
        event=r['event'];key=(run,r.get('frame'))
        if event=='resource':resources[r['id']]=r
        elif event=='state':states[r['id']]=r
        elif event=='frame_begin' and r.get('phase')==4:
            assert key not in expected,('duplicate original frame',key)
            expected[key]={role:dict(draws=0,targets={},issues=[]) for role in ROLES}
        elif event=='native_targets':
            roots[key]={(x['kind'],x['target']):x['resource'] for x in r['slots']}
        elif event=='command' and key in expected:
            s=states[r['state']];out=s.get('outputs',[])
            active=[x for x in out if x];native=roots[key]
            main=(s.get('depth') or {}).get('resource')==native[1,0]
            instanced=s.get('kind')=='raster' and r.get('kind') in (2,3)
            role=None
            if instanced and len(out)==8 and len(active)==8:role='material'
            elif main and instanced and (s.get('vs') or {}).get('sha256')==WATER_VS and (s.get('ps') or {}).get('sha256')==WATER_PS:
                role='water'
            elif any(x['resource']==native[0,14] for x in active):role='ui'
            if role is None:continue
            entry=expected[key][role];entry['draws']+=1
            if not main:entry['issues'].append('not_main_depth')
            required={'material':8,'water':2,'ui':1}[role]
            if len(active)!=required or any(out[i] is None for i in range(required)):
                entry['issues'].append('attachment_layout')
            root=resources[native[0,1]]
            for x in active:
                d=resources[x['resource']]
                if (d.get('kind')!=3 or d.get('width')!=root['width'] or d.get('height')!=root['height'] or
                    d.get('arraySize')!=1 or d.get('mips')!=1 or d.get('samples')!=1 or d.get('quality')!=0 or
                    d.get('format') not in PIXEL_BYTES):
                    entry['issues'].append('unsupported_descriptor')
                entry['targets'][x['resource']]={k:d.get(k) for k in ('width','height','format')}
    for roles in expected.values():
        for entry in roles.values():
            entry['allocations']=len(entry['targets'])
            entry['bytes']=sum(d['width']*d['height']*PIXEL_BYTES.get(d['format'],0) for d in entry['targets'].values())
    return expected


def expected_atlases(folder):
    expected={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        expected.update(census_records((json.loads(line) for line in file.open()),file.parent.name))
    return expected


def owner_events(folder):
    for file in (folder/'runtime').glob('*/compact-scene.jsonl'):
        for line in file.open():
            r=json.loads(line)
            if r.get('event') in ROLES.values() or r.get('event')=='color_sequence':yield file.parent.name,r


def accept_atlases(expected,events,pipeline_complete):
    groups={role:{} for role in ROLES};colors={};duplicates=[]
    for run,r in events:
        key=(run,r.get('frame'))
        if key not in expected:continue
        if r.get('event')=='color_sequence' and r.get('boundary')=='first_consumer':
            if key in colors:duplicates.append(['color_sequence',run,key[1]])
            colors[key]=r
        for role,event in ROLES.items():
            if r.get('event')!=event:continue
            if key in groups[role]:duplicates.append([role,run,key[1]])
            groups[role][key]=r
    valid=pipeline_complete and len(expected)==2 and not duplicates
    rows=[]
    for key,roles in sorted(expected.items()):
        summaries={};total=0
        color=colors.get(key,{})
        checks=[x for x in color.get('results',[]) if x.get('target') in EXACT_COLOR_TARGETS]
        pairs={(x.get('target'),x.get('eye')) for x in checks}
        passed=(color.get('readbackBudgetAvailable') is True and len(checks)==10 and
                pairs=={(target,eye) for target in EXACT_COLOR_TARGETS for eye in (0,1)} and
                all(x.get('available') is True and x.get('comparison',{}).get('available') is True and
                    x['comparison'].get('changedBytes')==0 for x in checks))
        color_summary=[dict(target=x['target'],eye=x['eye'],available=x.get('available'),
                            changedBytes=x.get('comparison',{}).get('changedBytes')) for x in checks]
        for role,e in roles.items():
            event=groups[role].get(key,{})
            owner=event.get('owner' if role=='ui' else 'report',{})
            good=(not e['issues'] and e['draws']>0 and e['bytes']>0 and
                  owner.get('failure')=='' and owner.get('draws')==e['draws'] and
                  owner.get('images')==owner.get('allocationCount')==e['allocations'] and
                  owner.get('bytes')==e['bytes'] and owner.get('previousLayoutBytes')==e['bytes']*2 and
                  owner.get('storageLayout')=='shared_native_address_atlas' and owner.get('initialClears')==0 and
                  owner.get('nativeColorSeeds')==0 and owner.get('oneCameraPerImage') is False and
                  owner.get('oneCameraPerDraw') is True and owner.get('disjointEyeRegions') is True and
                  owner.get('nativePixelShaderPreserved') is True and owner.get('nativeMaterialInputsPreserved') is True)
            summaries[role]=dict(passed=bool(good),expected=e,owner=owner)
            passed &= good;total+=e['bytes']
        rows.append(dict(run=key[0],frame=key[1],passed=bool(passed),roles=summaries,exactColorChecks=color_summary,
                         textureBytes=total,previousLayoutTextureBytes=total*2,savedTextureBytes=total))
        valid &= passed
    return dict(complete=bool(valid),pipelineComplete=bool(pipeline_complete),frames=rows,duplicateEvents=duplicates,
                accounting='Descriptor texture bytes; excludes alignment and driver overhead, not measured VRAM or GPU time.',
                performanceMeasured=False,wholePipelineReady=False)


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V227 one private native-address atlas per material/water/UI target; disjoint single-camera draws; unchanged compact consumers'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/name for name in ('menu-ui-report.json','conditional-sss-report.json','execution-report.json','scene-job.json')]
    assert all(read(PRIOR/name)['complete'] for name in ('menu-ui-report.json','conditional-sss-report.json'))
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    expected=expected_atlases(PRIOR);old={(run,r['frame'],r['event']):r for run,r in owner_events(PRIOR)}
    assert len(expected)==2
    for key,roles in expected.items():
        for role,e in roles.items():
            owner=old[*key,ROLES[role]]['owner' if role=='ui' else 'report']
            assert not e['issues'] and owner['draws']==e['draws'] and owner['images']==e['allocations']
            assert owner['bytes']==e['bytes']*2 and owner['failure']=='' and owner['nativeColorSeeds']==0
    write(BASE/'v226-atlas-reference.json',dict(complete=True,
        files=[dict(path=str(p),sha256=sha(p)) for p in files],
        frames=[dict(run=k[0],frame=k[1],roles=v) for k,v in expected.items()]))
    return job


def tests():
    configure();_tests()
    with (BASE/'atlas-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_shared_material_atlas.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'atlas-collector-tests.json',dict(passed=True,testCases=11))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['sharedMaterialAtlasTested']
    assert read(BASE/'atlas-collector-tests.json')==dict(passed=True,testCases=11)
    proof=BASE/'v226-atlas-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_shared_material_atlas.py'),
                 proof,BASE/'atlas-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V227 verified: shared private atlas, disjoint eye draws, unchanged menu/compute/depth acceptance.')


def collect():
    configure();previous.collect()
    result=accept_atlases(expected_atlases(BASE),owner_events(BASE),read(BASE/'conditional-sss-report.json')['complete'])
    write(BASE/'shared-material-atlas-report.json',result)
    print('V227 shared material atlas complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V227 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
