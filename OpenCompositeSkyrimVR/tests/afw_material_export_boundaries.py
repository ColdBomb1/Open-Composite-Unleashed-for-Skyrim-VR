"""V231: request full material snapshots only for actual comparison attempts."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_selective_material_exports as previous
from afw_menu_ui import engine_module
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v231-material-export-boundaries'
PRIOR=BASE.parent/'v230-selective-material-exports'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=231;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWNativeCoordinateMaterials.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp'}


def family_counts(folder,job):
    keys={x['vs']+x['ps'] for x in job['cases']};counts={}
    for file in (folder/'runtime').glob('*/execution.jsonl'):
        states={}
        for line in file.open():
            r=json.loads(line);event=r.get('event');key=(file.parent.name,r.get('frame'))
            if event=='state':states[r['id']]=r
            elif event=='frame_begin':counts[key]=0
            elif event=='command':
                s=states[r['state']];outputs=s.get('outputs',[])
                shader=(s.get('vs') or {}).get('sha256','')+(s.get('ps') or {}).get('sha256','')
                if s.get('kind')=='raster' and r.get('kind') in (2,3) and len(outputs)==8 and all(outputs) and shader in keys:
                    counts[key]+=1
    return counts


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V231 comparison snapshots after sampling gates; resource operations export only affected material images; unchanged pixel and coverage acceptance'
    write(BASE/'scene-job.json',job)
    report=read(PRIOR/'selective-material-exports-report.json');assert report['complete']
    files=[PRIOR/name for name in ('selective-material-exports-report.json','shared-material-atlas-report.json','scene-job.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    counts=family_counts(PRIOR,read(PRIOR/'scene-job.json'))
    reference=[]
    for frame in report['frames']:
        key=(frame['run'],frame['frame']);entry=frame['roles']['material']
        reference.append(dict(run=key[0],frame=key[1],familyDraws=counts[key],
            exports=entry['exports'],logicalExportBytes=entry['logicalExportBytes']))
    write(BASE/'v230-export-boundary-reference.json',dict(complete=True,frames=reference,
        files=[dict(path=str(p),sha256=sha(p)) for p in files],performanceMeasured=False))
    return job


def tests():
    configure();_tests()
    with (BASE/'export-boundary-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_material_export_boundaries.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'export-boundary-collector-tests.json',dict(passed=True,testCases=8))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['operationMaterialExportsTested']
    assert read(BASE/'export-boundary-collector-tests.json')==dict(passed=True,testCases=8)
    proof=BASE/'v230-export-boundary-reference.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_material_export_boundaries.py'),
                 proof,BASE/'export-boundary-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V231 verified: sampled snapshot boundaries, affected-image operation exports, unchanged pipeline acceptance.')


def accept_boundaries(atlas,exports_complete,events,counts,reference):
    expected={(f['run'],f['frame']) for f in atlas.get('frames',[])}
    ends={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if r.get('event')=='frame_end' and key in expected:
            duplicate |= key in ends;ends[key]=r
    prior=reference.get('frames',[])
    valid=(atlas.get('complete') is True and exports_complete and len(expected)==2 and
           set(ends)==expected and not duplicate and reference.get('complete') is True and len(prior)==2)
    rows=[]
    for f in atlas.get('frames',[]):
        key=(f['run'],f['frame']);end=ends.get(key,{});owner=f['roles']['material']['owner']
        requests=end.get('materialSnapshotRequests',-1);family=end.get('selectedFamilyDraws',-1)
        n=owner.get('consumerFlushes',-1);amount=owner.get('exportBytes',-1)
        issued=end.get('issued',-1);skipped=end.get('skipped',{})
        integers=(requests,family,n,amount,issued,*skipped.values())
        passed=(all(type(x) is int and x>=0 for x in integers) and family==counts.get(key) and
            issued<=requests<=issued+sum(skipped.values()) and requests<family and
            bool(prior) and n<min(x['exports'] for x in prior) and
            amount<min(x['logicalExportBytes'] for x in prior))
        for role,entry in f['roles'].items():
            o=entry['owner'];a=o.get('operationExports',-1);d=o.get('operationDeferredChecks',-1)
            passed &= (type(a) is int and type(d) is int and 0<=a<=o['consumerFlushes'] and
                       0<=d<=o['deferredExportChecks'])
        valid &= passed
        rows.append(dict(run=key[0],frame=key[1],passed=bool(passed),familyDraws=family,
            snapshotRequests=requests,comparisonDraws=issued,exports=n,logicalExportBytes=amount))
    return dict(complete=bool(valid),frames=rows,performanceMeasured=False,wholePipelineReady=False,
        accounting='Logical transfer counts in the correctness path. Reduced diagnostic exports are not live GPU timing gains.')


def collect():
    configure();previous.collect()
    events=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend((file.parent.name,json.loads(line)) for line in file.open())
    result=accept_boundaries(read(BASE/'shared-material-atlas-report.json'),
        read(BASE/'selective-material-exports-report.json')['complete'],events,
        family_counts(BASE,read(BASE/'scene-job.json')),read(BASE/'v230-export-boundary-reference.json'))
    write(BASE/'material-export-boundaries-report.json',result)
    print('V231 material export boundaries complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V231 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
