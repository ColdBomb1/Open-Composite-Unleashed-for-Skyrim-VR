"""V221: preserve water raster/depth coordinates after geometry delegation."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_geometry_depth_owner as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v221-native-water-raster'
PRIOR = BASE.parent/'v220-geometry-depth-owner'
WATER = BASE.parent/'v191-water-materials'
CODES = {'040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681',
         'c742f2f303a5cf8aa7c5a1f56dd565958a1d5533018f5165b5e51dd4083a4d73'}
read, write = previous.read, previous.write
_configure, _prepare, _verify, _tests = previous.configure, previous.prepare, previous.verify, previous.tests


def configure():
    previous.BASE=BASE
    previous.configure=configure
    _configure()
    previous.previous.prepare=prepare
    engine=previous.previous.engine
    engine.PRIOR=PRIOR
    engine.prepare=prepare
    engine.verify=verify
    engine.trace.prepare=prepare
    engine.trace.PRIOR=PRIOR
    engine.trace.census.VERSION=221
    engine.trace.census.verify=verify
    engine.JOB_CHANGES={'programs'}
    engine.CHANGED={'AFWCompactSceneInputs.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h',
                    'AFWNativeWaterRaster.h','AFWNativeWaterRasterTests.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}


def compile():
    BASE.mkdir(exist_ok=True)
    bank={p['original']['sha256']:p for p in read(PRIOR/'scene-job.json')['programs']}
    catalog=read(WATER/'camera-job.json')
    native=Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
    exe=INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'
    proof=[]
    for modified in (False,True):
        tag='native-raster' if modified else 'reference'
        overlay=BASE/(tag+'-overlay')
        if not overlay.exists():shutil.copytree(WATER/'overlay',overlay)
        source=(WATER/'overlay/Water.hlsl').read_text()
        if modified:
            # Replace only the right-eye camera's existing phase correction.
            # Left-eye code is unchanged, without even an extra helper call.
            marker="input.HPosition.x -= 1.0;"
            assert source.count(marker)==2
            source=source.replace(marker,"input.HPosition.x -= SharedData::BufferDim.x;")
        (overlay/'Water.hlsl').write_text(source)
        manifest=read(WATER/'overlay-manifest.json')
        for f in manifest['overlayFiles']:f['sha256']=sha(overlay/f['path'])
        manifestPath=BASE/(tag+'-overlay-manifest.json');write(manifestPath,manifest)
        job=read(WATER/'camera-job.json');job['bytecodeOutput']=str(BASE/(tag+'-bytecode'))
        job['requests']=[dict(r,nativeBytecodeFile=bank[r['nativeSHA256']]['original']['path'])
                         for r in catalog['requests'] if r['nativeSHA256'] in CODES]
        assert len(job['requests'])==2
        jobPath=BASE/(tag+'-job.json');write(jobPath,job)
        result=BASE/(tag+'-results.jsonl')
        with (BASE/(tag+'-compile.txt')).open('w') as log:
            subprocess.run([str(exe),str(native),str(overlay),str(jobPath),str(manifestPath),str(result)],
                           check=True,stdout=log,stderr=subprocess.STDOUT)
        rows=[json.loads(line) for line in result.read_text().splitlines()]
        for row in rows:
            request=next(r for r in job['requests'] if r['ordinal']==row['ordinal'])
            assert row['native']['matched'] and len(row['variants'])==2,row
            assert all(v['compiled'] and v['compatibleABI'] for v in row['variants']),row
            if not modified:
                assert [v['sha256'] for v in row['variants']]==[a['sha256'] for a in bank[request['nativeSHA256']]['cameras']]
            else:
                assert row['variants'][0]['sha256']==bank[request['nativeSHA256']]['cameras'][0]['sha256']
        proof.append(dict(job=str(jobPath),results=str(result),manifest=str(manifestPath)))
    for p in proof:
        for k in list(p):p[k+'SHA256']=sha(Path(p[k]))
    write(BASE/'water-raster-compiler-proof.json',dict(compilerSHA256=sha(exe),groups=proof))


def add_programs(job):
    proof=read(BASE/'water-raster-compiler-proof.json')
    assert proof['compilerSHA256']==sha(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe')
    for group in proof['groups']:
        for k in ('job','results','manifest'):assert sha(Path(group[k]))==group[k+'SHA256']
        manifest=Path(group['manifest'])
        overlay=manifest.parent/manifest.name.replace('-overlay-manifest.json','-overlay')
        for f in read(manifest)['overlayFiles']:assert sha(overlay/f['path'])==f['sha256']
    group=proof['groups'][1]
    requests={r['ordinal']:r for r in read(Path(group['job']))['requests']}
    bank={p['original']['sha256']:p for p in job['programs']}
    for row in map(json.loads,Path(group['results']).read_text().splitlines()):
        code=requests[row['ordinal']]['nativeSHA256']
        bank[code]['nativeRasterPixels']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in row['variants']]
        for a in bank[code]['nativeRasterPixels']:assert sha(Path(a['path']))==a['sha256']


def prepare():
    configure();job=_prepare()
    add_programs(job)
    job['candidateDefinition']='V221 single-camera water uses native raster/depth addresses and compact sampled inputs'
    write(BASE/'scene-job.json',job)
    return job


def tests():
    configure();_tests()
    with (BASE/'water-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_native_water_raster.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'water-collector-tests.json',dict(passed=True,testCases=5))


def verify():
    configure()
    # V219's verifier compares its original program schema against V218.
    # Give only that legacy component verifier a projection without the new
    # field. The generic verifier still reads/hashes the actual manifest, and
    # below we qualify every extension asset and require all other bytes equal.
    legacy=previous.previous
    original_read=legacy.read
    def component_read(path):
        result=original_read(path)
        if Path(path)==BASE/'scene-job.json':
            for program in result['programs']:program.pop('nativeRasterPixels',None)
        return result
    legacy.read=component_read
    try:_verify()
    finally:legacy.read=original_read
    job=read(BASE/'scene-job.json')
    reference=json.loads(json.dumps(job));add_programs(reference);assert reference==job
    old=read(PRIOR/'scene-job.json');new=json.loads(json.dumps(job))
    for p in new['programs']:p.pop('nativeRasterPixels',None)
    assert new['programs']==old['programs']
    for device in ('hardware','warp'):
        assert read(BASE/f'scene-{device}.json')['nativeWaterRasterTested']
        manifest=read(BASE/f'manifest-{device}.json')
        assert manifest['nativeWaterRasterPolicyTested'] and manifest['createdWaterRasterShaders']==4
    verification=read(BASE/'verification.json')
    proof=read(BASE/'water-raster-compiler-proof.json')
    assets=[Path(__file__),BASE/'water-raster-compiler-proof.json']
    for g in proof['groups']:
        assets.extend(Path(g[k]) for k in ('job','results','manifest'))
        manifest=Path(g['manifest']);overlay=manifest.parent/manifest.name.replace('-overlay-manifest.json','-overlay')
        assets.extend(overlay/f['path'] for f in read(manifest)['overlayFiles'])
    assets.extend(Path(a['path']) for p in job['programs'] for a in p.get('nativeRasterPixels',[]))
    verification['assets'].extend(dict(path=str(p),sha256=sha(p)) for p in assets)
    for p in (INPUT/'src/AFWNativeWaterRaster.h',INPUT/'tests/AFWNativeWaterRasterTests.h'):
        snapshot=BASE/'source-snapshots'/p.name;shutil.copyfile(p,snapshot)
        verification['sourceFiles'].append(dict(path=str(p),snapshot=str(snapshot),sha256=sha(p)))
    assert read(BASE/'water-collector-tests.json')==dict(passed=True,testCases=5)
    for p in (BASE/'water-collector-tests.json',Path(__file__).with_name('test_afw_native_water_raster.py')):
        verification['assets'].append(dict(path=str(p),sha256=sha(p)))
    write(BASE/'verification.json',verification)
    print('V221 verified: single-camera native water raster with compact inputs; no depth rerender.')


def collect():
    configure();previous.collect()
    prior=read(BASE/'geometry-depth-owner-report.json')
    events=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend(dict(run=p.parent.name,**r) for line in p.open()
                      if (r:=json.loads(line)).get('event')=='depth_stream_end')
    valid=prior['complete'] and water_acceptance(events)
    write(BASE/'native-water-raster-report.json',dict(complete=bool(valid),frames=events,performanceMeasured=False))
    print('V221 native water raster complete:',bool(valid))


def water_acceptance(events):
    valid=len(events)==2
    for event in events:
        report=event['report'];water=report['waterMaterials'];raster=report['nativeWaterRaster']
        valid &= raster['draws']==2*water['draws']>0 and raster['nativeColorSeeds']==0
        valid &= not report['failures'] and report['fullscreenDraws']==17
        valid &= len(water['filteredCoverage'])>=2 and {x['eye'] for x in water['filteredCoverage']}=={0,1} and all(x['certified'] for x in water['filteredCoverage'])
    return bool(valid)


def deploy():
    configure();previous.deploy()
    print('V221 armed; Skyrim was not launched.')


def restore():
    configure();previous.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
