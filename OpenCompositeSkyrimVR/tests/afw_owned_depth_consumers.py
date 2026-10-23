"""V211: feed independently produced depth into retained single-eye consumers."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_depth_slices as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

engine = previous.engine
BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v211-owned-depth-consumers'
PRIOR = previous.BASE
read, write = engine.read, engine.write
TARGETS = previous.TARGETS
_tests, _verify, _deploy, _collect, _restore = (
    previous._tests, previous._verify, previous._deploy, previous._collect, previous._restore)


def prepare():
    BASE.mkdir(exist_ok=True)
    for name in ('known-programs.json', 'capture.request', 'overlay-manifest.json',
                 'shader-change-proof.json', 'v204-evidence.json', 'v205-raster-evidence.json',
                 'store-compiler-job.json', 'store-compiler-results.jsonl', 'store-overlay-manifest.json'):
        source, target = PRIOR/name, BASE/name
        if target.exists():
            assert sha(target) == sha(source), name
        else:
            shutil.copyfile(source, target)
    for name in ('overlay', 'store-overlay', 'store-bytecode'):
        if not (BASE/name).exists():
            shutil.copytree(PRIOR/name, BASE/name)
    evidence = read(PRIOR/'depth-slices-report.json')
    assert evidence['complete'] and evidence['nativeScreenDependenciesRemoved']
    assert all(f['report']['depthOnlyShaders'] and not f['report']['nativeDepthImports']
               and all(e['comparison']['changedBytes'] == 0 for e in f['results'])
               for f in evidence['frames'])
    write(BASE/'v210-evidence.json', dict(
        source=str(PRIOR/'depth-slices-report.json'), sha256=sha(PRIOR/'depth-slices-report.json'),
        frames=[dict(frame=f['frame'], report=f['report'],
                     eyes=[dict(eye=e['eye'], changedBytes=e['comparison']['changedBytes'])
                           for e in f['results']]) for f in evidence['frames']],
        complete=True, nativeScreenDependenciesRemoved=True, performanceMeasured=False))
    job = read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V211 shader-sampled depth uses independent owner; geometry depth retains matching raster precision',
               connectedOwnedDepth=True)
    assert job['nativeCoordinateDepth'] and job['nativeDepthOnly']
    assert set(job['comparisonColorTargets']) == TARGETS
    # Prior two native-depth comparisons plus two complete consumer-depth
    # comparisons. Keep the established 8 GiB total readback ceiling.
    budget = job['width']*job['height']*((30+4)*2+4)*4 + job['width']*job['height']*32
    assert budget < 8*1024**3
    write(BASE/'scene-job.json', job)
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'connectedOwnedDepth'}
    engine.CHANGED={'AFWCompactSceneTrial.h', 'AFWCompactDepthStream.h',
                    'AFWNativeCoordinateDepth.h', 'AFWCompactSceneTrialTests.cpp',
                    'AFWCompactBindingScope.h', 'AFWCompactDrawBindings.h', 'AFWCompactConnectedCompute.h', 'AFWCompactVolumetricBlur.h'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure
    engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=211
    engine.trace.census.ARTIFACT=BASE; engine.trace.census.verify=verify


def tests():
    configure(); prepare()
    targets=sorted({Path(name).stem for name in read(PRIOR/'tested-binaries.json')})
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT/'build/vs'), '--config', 'Release',
                        '--target', *targets, '--parallel', '6'], check=True,
                       stdout=log, stderr=subprocess.STDOUT)
    _tests()


def verify():
    configure(); _verify()
    for device in ('hardware', 'warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['nativeDepthSliceTested'] and r['ownedDepthConsumersTested']
        assert not read(BASE/f'scene-r32-{device}.json')['ownedDepthConsumersTested']
        assert read(BASE/f'manifest-{device}.json')['createdDepthSlices']==63
    old=read(PRIOR/'scene-job.json'); new=read(BASE/'scene-job.json')
    assert new['programs']==old['programs'] and new['comparisonPrograms']==old['comparisonPrograms']
    r=read(BASE/'verification.json')
    for p in (Path(__file__), INPUT/'src/AFWNativeCoordinateDepth.h', INPUT/'src/AFWCompactDepthStream.h'):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    p=BASE/'v210-evidence.json';r['assets'].append(dict(path=str(p),sha256=sha(p)))
    r.update(connectedOwnedDepth=True, nativeDepthImports=0, performanceMeasured=False, wholePipelineReady=False)
    write(BASE/'verification.json',r)
    print('V211 verified: unchanged shaders, independent depth feeds retained consumers, shader reads separated from raster depth tests.')


def deploy():
    configure(); _deploy()
    print('V211 armed; no game launch.')


def collect():
    configure(); _collect()
    native=read(BASE/'native-stores-report.json')
    frames=[]; consumers=[]; streams=[]; colors=[]
    for source in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in source.open():
            row=json.loads(line); event=row.get('event')
            target={'native_coordinate_depth_end':frames,'owned_depth_consumers_end':consumers,
                    'depth_stream_end':streams,'color_sequence':colors}.get(event)
            if target is not None: target.append(dict(run=source.parent.name,**row))
    streams=[s for s in streams if s['report'].get('ownedMainDepth')]
    def exact(row):
        return (row['readbackBudgetAvailable'] and {x['eye'] for x in row['results']}=={0,1}
                and all(x.get('comparison',{}).get('available') and x['comparison']['changedBytes']==0
                        for x in row['results']))
    depthOK=(len(frames)==2 and all(exact(f) and f['report']['ready'] and not f['report']['failure']
             and f['report']['depthOnlyShaders'] and not f['report']['nativeDepthImports']
             and not f['report']['nativeScreenInputBindings'] for f in frames))
    consumerOK=(len(consumers)==2 and all(exact(c) for c in consumers) and len(streams)==2
                and all(s['report']['mainValid'] and not s['report']['failures']
                        and not s['report']['ownedDepthFailed'] and s['report']['ownedDepthImports']>0
                        and s['report']['geometryDepthPreserved'] and s['report']['ownedDepthShaderReads']>0
                        and s['report']['ownedDepthCopies']>0
                        and s['report']['connectedComputeDispatches']>0 and s['report']['fullscreenDraws']>0
                        and not s['report']['nativeDepthSeeded'] for s in streams))
    comparisons=[x for x in native['comparisons'] if x['event']=='comparison']
    def materialOK(c):
        if c.get('connectedFailure') or not c.get('bothEyesExercised'):return False
        if not c.get('comparisonPipeline',{}).get('nativeRasterStores'):return False
        for mode in ('results','connectedResults'):
            if {e['eye'] for e in c.get(mode,[])}!={0,1}:return False
            for e in c[mode]:
                if {i['sourceTarget']['target'] for i in e['images']
                    if i.get('available') and i['sourceTarget']['kind']==0}!=TARGETS:return False
        return True
    missing=sorted({c['ps'] for c in read(BASE/'scene-job.json')['cases']}
                   -{c['ps'] for c in comparisons if materialOK(c)})
    complete=depthOK and consumerOK and bool(comparisons) and not missing and all(materialOK(c) for c in comparisons)
    write(BASE/'owned-depth-consumers-report.json', dict(complete=complete,depthComplete=depthOK,
        consumersComplete=consumerOK,frames=frames,consumers=consumers,streams=streams,colors=colors,
        comparisons=comparisons,missingPrograms=missing,materialConstants=native['materialConstants'],
        note='Completeness certifies depth and coverage of diagnostics, not exact color equality or performance.',
        performanceMeasured=False,wholePipelineReady=False))
    print('V211 collection complete:',complete)


def restore():
    configure(); _restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
