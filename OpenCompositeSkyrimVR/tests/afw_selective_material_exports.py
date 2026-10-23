"""V230: export private material colors only for a current consumer or foreign writer."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_partial_water_revision as previous
from afw_shared_material_atlas import PIXEL_BYTES
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v230-selective-material-exports'
PRIOR=BASE.parent/'v229-partial-water-revision'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.previous.previous.previous.engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=230;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeCoordinateMaterials.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V230 referenced material exports with conservative unknown-access fallback, unchanged selected comparisons and resource operations'
    write(BASE/'scene-job.json',job)
    names=('partial-water-revision-report.json','material-seed-cache-report.json','shared-material-atlas-report.json',
           'menu-ui-report.json','execution-report.json','scene-job.json')
    files=[PRIOR/n for n in names]
    assert all(read(PRIOR/n)['complete'] for n in names[:4])
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    baseline=[]
    for frame in read(PRIOR/'shared-material-atlas-report.json')['frames']:
        roles={}
        for role,entry in frame['roles'].items():
            o=entry['owner'];assert o['consumerFlushes']%o['images']==0
            roles[role]=dict(draws=o['draws'],exports=o['consumerFlushes'],
                             logicalExportBytes=o['bytes']*(o['consumerFlushes']//o['images']))
        baseline.append(dict(run=frame['run'],frame=frame['frame'],roles=roles))
    write(BASE/'v229-export-reference.json',dict(complete=True,frames=baseline,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'export-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_selective_material_exports.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'export-collector-tests.json',dict(passed=True,testCases=5))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['selectiveMaterialExportsTested']
    assert read(BASE/'export-collector-tests.json')==dict(passed=True,testCases=5)
    proof=BASE/'v229-export-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_selective_material_exports.py'),
                 proof,BASE/'export-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V230 verified: selective exports, foreign-writer preservation, unknown-access fallback, unchanged image and water coverage acceptance.')


def accept_exports(atlas,water_complete):
    valid=atlas.get('complete') is True and water_complete and len(atlas.get('frames',[]))==2
    rows=[]
    for frame in atlas.get('frames',[]):
        roles={};passed=True
        for role,entry in frame['roles'].items():
            o=entry['owner'];e=entry['expected']
            count=o.get('consumerFlushes',-1);amount=o.get('exportBytes',-1);deferred=o.get('deferredExportChecks',-1)
            good=(all(type(x) is int and x>=0 for x in (count,amount,deferred)) and
                  o.get('exportPolicy')=='referenced_inputs_or_foreign_outputs' and
                  count>=e['allocations'] and amount>=e['bytes'])
            # The exact byte sizes are already checked by the inherited native
            # descriptor census; use its complete DXGI table for export bounds.
            sizes=[d['width']*d['height']*PIXEL_BYTES[d['format']] for d in e['targets'].values()]
            good = good and bool(sizes) and min(sizes)*count<=amount<=max(sizes)*count
            legacy_count=o['draws']*e['allocations'] if role=='water' else None
            if role=='water':good &= count<legacy_count and deferred>0
            passed &= good
            roles[role]=dict(passed=bool(good),exports=count,logicalExportBytes=amount,deferredChecks=deferred,
                             legacyWaterExports=legacy_count)
        valid &= passed
        rows.append(dict(run=frame['run'],frame=frame['frame'],passed=bool(passed),roles=roles,
                         logicalExportBytes=sum(x['logicalExportBytes'] for x in roles.values())))
    return dict(complete=bool(valid),waterComplete=bool(water_complete),frames=rows,
                performanceMeasured=False,wholePipelineReady=False,
                accounting='Logical export payload, not GPU timing. Deferred checks are not counted as saved copies.')


def collect():
    configure();previous.collect()
    result=accept_exports(read(BASE/'shared-material-atlas-report.json'),read(BASE/'partial-water-revision-report.json')['complete'])
    result['priorReference']=read(BASE/'v229-export-reference.json')['frames']
    write(BASE/'selective-material-exports-report.json',result)
    print('V230 selective material exports complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V230 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
