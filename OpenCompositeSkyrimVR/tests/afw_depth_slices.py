"""V210: strip unused lighting from clear/draw-owned hardware depth shaders."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_native_stores as engine
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v210-depth-slices'
PRIOR = BASE.parent/'v209-native-coordinate-depth'
read, write = engine.read, engine.write
_tests, _verify, _deploy, _collect, _restore = engine.tests, engine.verify, engine.deploy, engine.collect, engine.restore
TARGETS = {1, 7, 71, 68, 69, 70, 72, 73}


def evidence():
    r=read(PRIOR/'native-coordinate-depth-report.json')
    assert r['complete'] and all(not f['report']['failure'] for f in r['frames'])
    assert all(e['comparison']['changedBytes']==0 for f in r['frames'] for e in f['results'])
    rows=[]
    for c in r['comparisons']:
        for e in c['connectedResults']:
            for i in e['images']:
                rows.append(dict(ps=c['ps'],eye=e['eye'],target=i['sourceTarget'],changedPixels=i['changedPixels'],
                    boundary=i.get('boundaryDifference'),hdr=i.get('linearHDRDifference'),motion=i.get('motionVectorDifference')))
    write(BASE/'v209-evidence.json',dict(depthExact=True,nativeDepthImports=0,materials=rows,
        materialConstants=r['materialConstants'],performanceMeasured=False))


def compiler_inputs():
    import afw_compact_glint_coordinates as glint
    job=read(PRIOR/'scene-job.json')
    pixels={p['original']['sha256']:p for p in job['programs'] if p['stage']==1 and not p.get('connectedRaster')}
    native=read(glint.CATALOG/'all-replay-job.json')
    later=read(BASE.parent/'v198-hair-materials/camera-job.json')
    records={}
    for r in native['requests']+later['requests']:
        if r['nativeSHA256'] in pixels: records.setdefault(r['nativeSHA256'],r)
    assert set(records)==set(pixels)
    native['requests']=list(records.values())
    for r in native['requests']:r['nativeBytecodeFile']=pixels[r['nativeSHA256']]['original']['path']
    native.update(depthOnly=True,bytecodeOutput=str(BASE/'depth-bytecode'))
    write(BASE/'depth-compiler-job.json',native);write(BASE/'depth-source-manifest.json',dict(overlayFiles=[]))
    return native


def compile():
    import afw_compact_glint_coordinates as glint
    BASE.mkdir(exist_ok=True);compiler_inputs()
    with (BASE/'depth-compiler-log.txt').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(glint.NATIVE),str(BASE),
            str(BASE/'depth-compiler-job.json'),str(BASE/'depth-source-manifest.json'),str(BASE/'depth-compiler-results.jsonl')],
            check=True,stdout=log,stderr=subprocess.STDOUT)


def prepare():
    BASE.mkdir(exist_ok=True)
    for name in ('known-programs.json', 'capture.request', 'overlay-manifest.json', 'shader-change-proof.json',
                 'v204-evidence.json', 'v205-raster-evidence.json', 'store-compiler-job.json',
                 'store-compiler-results.jsonl', 'store-overlay-manifest.json'):
        source, target = PRIOR/name, BASE/name
        if target.exists():
            assert sha(target) == sha(source), name
        else:
            shutil.copyfile(source, target)
    for name in ('overlay', 'store-overlay', 'store-bytecode'):
        if not (BASE/name).exists():
            shutil.copytree(PRIOR/name, BASE/name)
    evidence()
    job = read(PRIOR/'scene-job.json')
    compiler=compiler_inputs();requests={r['ordinal']:r for r in compiler['requests']}
    slices={};costs=[]
    for line in (BASE/'depth-compiler-results.jsonl').read_text().splitlines():
        row=json.loads(line);assert not row.get('error') and row['native']['matched'],row
        assert len(row['variants'])==1
        v=row['variants'][0];assert v['compiled'] and v['depthOnlyCompatible'],row
        assert sha(Path(v['bytecodeFile']))==v['sha256']
        name=requests[row['ordinal']]['nativeSHA256'];assert name not in slices
        slices[name]=dict(path=v['bytecodeFile'],sha256=v['sha256'])
        costs.append(dict(native=name,path=row['recipe']['path'],**{k:v[k] for k in (
            'nativeInstructions','sliceInstructions','nativeTextureInstructions','sliceTextureInstructions','resources')}))
    assert len(slices)==len(requests)
    for p in job['programs']:
        if p['original']['sha256'] in slices:p['depthOnly']=slices[p['original']['sha256']]
    write(BASE/'depth-slice-instructions.json',dict(programs=costs,performanceMeasured=False,
        note='Static compiler instructions are not measured GPU time. Original source, macros and optimization flags are retained.'))
    job.update(candidateDefinition='V210 single-camera owned hardware depth with source-derived discard/depth-only shaders',
               nativeCoordinateDepth=True,nativeDepthOnly=True)
    assert set(job['comparisonColorTargets']) == TARGETS
    # Two complete depth comparisons add 16 bytes per native pixel across
    # both frames, including both readbacks per comparison. Do not raise cap.
    budget = job['width']*job['height']*((30+4)*2+4)*4 + job['width']*job['height']*16
    assert budget < 8*1024**3
    write(BASE/'scene-job.json', job)
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'nativeDepthOnly','programs'}
    engine.CHANGED={'AFWCompactSceneTrial.h','AFWCompactSceneInputs.h','AFWCompactSceneTrialTests.cpp','AFWNativeCoordinateDepth.h','AFWCompactCatalogReplay.cpp','AFWCompactManifestTests.cpp'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure; engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=210
    engine.trace.census.ARTIFACT=BASE; engine.trace.census.verify=verify


def tests():
    configure(); prepare()
    targets=sorted({Path(name).stem for name in read(PRIOR/'tested-binaries.json')})
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT/'build/vs'), '--config', 'Release',
            '--target', *targets, '--parallel', '6'], check=True, stdout=log, stderr=subprocess.STDOUT)
    _tests()


def verify():
    configure(); _verify()
    for device in ('hardware', 'warp'):
        d24=read(BASE/f'scene-{device}.json')
        d32=read(BASE/f'scene-r32-{device}.json')
        assert d24['nativeCoordinateDepthTested'] and d24['nativeCoordinateDepthGradientTested'] and d24['nativeDepthSliceTested']
        assert read(BASE/f'manifest-{device}.json')['createdDepthSlices']==63
        assert not d32['nativeCoordinateDepthTested']
        assert d24['exactBoundaryAttributionTested'] and d32['exactBoundaryAttributionTested']
        assert read(BASE/f'native-stores-{device}.json')['conversionMidpointsTested']
    r=read(BASE/'verification.json')
    for p in (Path(__file__),INPUT/'src/AFWNativeCoordinateDepth.h',INPUT/'src/AFWDepthOnlyProgram.h',INPUT/'tests/AFWCompactCatalogReplay.cpp'):
        dst=BASE/'source-snapshots'/p.name; shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    for p in [BASE/n for n in ('v209-evidence.json','depth-compiler-job.json','depth-source-manifest.json','depth-compiler-results.jsonl','depth-slice-instructions.json')]+list((BASE/'depth-bytecode').glob('*.dxbc')):
        r['assets'].append(dict(path=str(p),sha256=sha(p)))
    old=read(PRIOR/'scene-job.json');new=read(BASE/'scene-job.json')
    assert [dict((k,v) for k,v in p.items() if k!='depthOnly') for p in new['programs']]==old['programs']
    r['depthOnlyPrograms']=sum('depthOnly' in p for p in new['programs'])
    r.update(nativeDepthImports=0, privateDepthUsesNativeRasterAddresses=True,
             originalDepthPixelShaderPreserved=False,depthSliceSourceMatched=True,
             performanceMeasured=False, wholePipelineReady=False)
    write(BASE/'verification.json', r)
    print('V210 verified: source-derived depth slices, one-camera geometry, unchanged material shaders.')


def deploy():
    configure(); _deploy()
    print('V210 armed; no game launch.')


def collect():
    configure(); _collect()
    native=read(BASE/'native-stores-report.json')
    frames=[]
    for source in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in source.open():
            row=json.loads(line)
            if row.get('event')=='native_coordinate_depth_end':
                frames.append(dict(run=source.parent.name, **row))
    def frame_complete(row):
        r=row['report']
        return (r['ready'] and not r['failure'] and r['draws']>0 and r['clears']>0 and r['hardwareDepth']
            and r['nativeDepthImports']==0 and r.get('depthOnlyShaders') and r['rasterAddressWidth']==2*r['activeEyeWidth']
            and row['readbackBudgetAvailable'] and {x['eye'] for x in row['results']}=={0,1}
            and all(x.get('comparison',{}).get('available') and x['comparison']['changedBytes']==0 for x in row['results']))
    comparisons=[x for x in native['comparisons'] if x['event']=='comparison']
    def material_complete(row):
        if row.get('connectedFailure') or not row.get('bothEyesExercised'):
            return False
        pipe=row.get('comparisonPipeline',{})
        if not pipe.get('nativeRasterStores') or pipe.get('depthSource')!='owned native-coordinate single-camera clear/draw stream':
            return False
        for mode in ('results','connectedResults'):
            if {x['eye'] for x in row.get(mode,[])}!={0,1}:
                return False
            for eye in row[mode]:
                actual={x['sourceTarget']['target'] for x in eye['images']
                    if x.get('available') and x['sourceTarget']['kind']==0}
                if actual!=TARGETS:
                    return False
        return True
    expected={x['ps'] for x in read(BASE/'scene-job.json')['cases']}
    missing=sorted(expected-{x['ps'] for x in comparisons if material_complete(x)})
    complete=(len(frames)==2 and all(frame_complete(x) for x in frames) and bool(comparisons)
              and not missing and all(material_complete(x) for x in comparisons))
    dependenciesRemoved=bool(frames) and all(not f['report']['nativeScreenInputBindings'] for f in frames)
    write(BASE/'depth-slices-report.json', dict(complete=complete,
        frames=frames, comparisons=comparisons, missingPrograms=missing,
        nativeScreenDependenciesRemoved=dependenciesRemoved,
        materialConstants=native['materialConstants'],
        comparison='Original translated path uses native depth; ordered writer uses private depth from observed clears and depth-only single-camera draws.',
        performanceMeasured=False, wholePipelineReady=False))
    print('V210 collection complete:', complete)


def restore():
    configure(); _restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
