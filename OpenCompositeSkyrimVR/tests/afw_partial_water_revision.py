"""V229: preserve partial-water ownership while tracking retained-color revisions."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import afw_material_seed_cache as previous
from verify_afw_compact_boundaries import ROOT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v229-partial-water-revision'
PRIOR=BASE.parent/'v228-material-seed-cache'
read,write=previous.read,previous.write
_configure,_prepare,_tests,_verify=previous.configure,previous.prepare,previous.tests,previous.verify


def configure():
    previous.BASE=BASE;previous.configure=configure;previous.prepare=prepare
    _configure()
    engine=previous.previous.previous.previous.engine_module()
    engine.PRIOR=PRIOR;engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=229;engine.trace.census.verify=verify
    engine.verify=verify;engine.JOB_CHANGES=set()
    engine.CHANGED={'AFWCompactDepthStream.h','AFWCompactWaterInputTests.cpp'}


def prepare():
    configure();job=_prepare()
    job['candidateDefinition']='V229 retained-color revision bookkeeping preserves the separate partial-water coverage contract; synchronized atlas reuse unchanged'
    write(BASE/'scene-job.json',job)
    files=[PRIOR/name for name in ('material-seed-cache-report.json','execution-report.json','scene-job.json')]
    files+=list((PRIOR/'runtime').glob('*/execution.jsonl'))+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    assert not read(PRIOR/'material-seed-cache-report.json')['complete']
    failures=[]
    for file in (PRIOR/'runtime').glob('*/compact-scene.jsonl'):
        for line in file.open():
            r=json.loads(line)
            if r.get('event')=='command_failure':
                failures.append(dict(run=file.parent.name,frame=r['frame'],reason=r['reason'],
                    materialOwner=r['materialOwner'],waterMaskOwner=r['waterMaskOwner'],command=r['command']))
    assert len(failures)==1 and failures[0]['reason']=='invalid map<K, T> key'
    write(BASE/'v228-failure-evidence.json',dict(complete=False,failures=failures,
        files=[dict(path=str(p),sha256=sha(p)) for p in files]))
    return job


def tests():
    configure();_tests()
    with (BASE/'partial-water-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_partial_water_revision.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'partial-water-collector-tests.json',dict(passed=True,testCases=4))


def verify():
    configure();_verify()
    for device in ('hardware','warp'):
        assert read(BASE/f'water-inputs-{device}.json')['partialWaterRevisionTested']
    assert read(BASE/'partial-water-collector-tests.json')==dict(passed=True,testCases=4)
    proof=BASE/'v228-failure-evidence.json'
    for item in read(proof)['files']:assert sha(Path(item['path']))==item['sha256']
    result=read(BASE/'verification.json')
    for path in (Path(__file__),Path(__file__).with_name('test_afw_partial_water_revision.py'),
                 proof,BASE/'partial-water-collector-tests.json'):
        result['assets'].append(dict(path=str(path),sha256=sha(path)))
    write(BASE/'verification.json',result)
    print('V229 verified: partial water remains partial, retained writes advance revisions and unchanged image/copy acceptance.')


def accept_water(cache,events):
    expected={(r['run'],r['frame']) for r in cache.get('frames',[])}
    rows={};duplicate=False
    for run,r in events:
        key=(run,r.get('frame'))
        if r.get('event')!='depth_stream_end' or key not in expected:continue
        duplicate |= key in rows
        rows[key]=r['report']
    valid=cache.get('complete') is True and len(expected)==2 and set(rows)==expected and not duplicate
    result=[]
    for key,r in rows.items():
        water=r.get('waterMaterials',{});coverage=water.get('filteredCoverage',[]);native=r.get('nativeWaterRaster',{})
        passed=(water.get('enabled') is True and water.get('failed') is False and water.get('draws',0)>0 and
                water.get('blendConnected') is True and water.get('blendSourceConnected') is True and
                native.get('draws')==2*water['draws'] and native.get('nativeColorSeeds')==0 and
                len(coverage)==2 and {x.get('eye') for x in coverage}=={0,1} and
                all(x.get('available') is True and x.get('certified') is True and
                    x.get('undefinedFilteredSamples')==0 and x.get('fullImageValidity') is False for x in coverage))
        valid &= passed
        result.append(dict(run=key[0],frame=key[1],passed=bool(passed),water=water,nativeRaster=native))
    return dict(complete=bool(valid),seedCacheComplete=cache.get('complete') is True,frames=result,
                performanceMeasured=False,wholePipelineReady=False)


def collect():
    configure();previous.collect()
    events=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend((file.parent.name,json.loads(line)) for line in file.open())
    result=accept_water(read(BASE/'material-seed-cache-report.json'),events)
    write(BASE/'partial-water-revision-report.json',result)
    print('V229 partial water and seed cache complete:',result['complete'])


def deploy():
    configure();previous.deploy();print('V229 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
