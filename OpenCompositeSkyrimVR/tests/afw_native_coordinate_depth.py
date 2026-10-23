"""V209: qualify a clear/draw-owned depth stream for native-coordinate stores."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_native_stores as engine
from verify_afw_compact_boundaries import INPUT, ROOT, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v209-native-coordinate-depth'
PRIOR = BASE.parent/'v208-material-boundaries'
read, write = engine.read, engine.write
_tests, _verify, _deploy, _collect, _restore = engine.tests, engine.verify, engine.deploy, engine.collect, engine.restore
TARGETS = {1, 7, 71, 68, 69, 70, 72, 73}


def evidence():
    material = read(PRIOR/'material-boundaries-report.json')
    native = read(PRIOR/'native-stores-report.json')
    assert material['complete'] and native['complete'] and not native['missingPrograms']
    assert all(x['verifiedBoundPixelSnapshots'] and not x['missing'] for x in native['materialConstants'])
    rows = []
    for comparison in native['comparisons']:
        if comparison['event'] != 'comparison':
            continue
        for mode in ('results', 'connectedResults'):
            for eye in comparison[mode]:
                for image in eye['images']:
                    rows.append(dict(ps=comparison['ps'], mode=mode, eye=eye['eye'],
                        target=image['sourceTarget'], changedPixels=image.get('changedPixels'),
                        boundary=image.get('boundaryDifference'), hdr=image.get('linearHDRDifference'),
                        motion=image.get('motionVectorDifference')))
    write(BASE/'v208-evidence.json', dict(materials=rows,
        materialConstants=native['materialConstants'], performanceMeasured=False,
        conclusion='All eight outputs were available in both paths and eyes. Large specular errors were confined '
        'to the outermost pixel protected by the shadow bounds fix. Interior HDR error was at most 0.0009765625; '
        'motion error was below 0.007 pixels. These are measured residuals, not bit equality. '
        'V209 preserves the shaders and bounds and replaces the ordered writer native depth reference with '
        'private depth built from observed clears and one-camera draws at native raster addresses.'))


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
    job.update(candidateDefinition='V209 owned hardware depth at native raster coordinates feeding ordered single-eye material stores',
               nativeCoordinateDepth=True)
    assert set(job['comparisonColorTargets']) == TARGETS
    # Two complete depth comparisons add 16 bytes per native pixel across
    # both frames, including both readbacks per comparison. Do not raise cap.
    budget = job['width']*job['height']*((30+4)*2+4)*4 + job['width']*job['height']*16
    assert budget < 8*1024**3
    write(BASE/'scene-job.json', job)
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'nativeCoordinateDepth'}
    engine.CHANGED={'AFWCompactSceneTrial.h', 'AFWCompactSceneTrialTests.cpp', 'AFWCompactNativeStoreTests.cpp'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure; engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=209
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
        assert d24['nativeCoordinateDepthTested'] and d24['nativeCoordinateDepthGradientTested'] and d24['intentionalDepthOnlyNotices'] > 0
        assert not d32['nativeCoordinateDepthTested']
        assert d24['exactBoundaryAttributionTested'] and d32['exactBoundaryAttributionTested']
        assert read(BASE/f'native-stores-{device}.json')['conversionMidpointsTested']
    r=read(BASE/'verification.json')
    for p in (Path(__file__), INPUT/'src/AFWNativeCoordinateDepth.h'):
        dst=BASE/'source-snapshots'/p.name; shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    p=BASE/'v208-evidence.json'; r['assets'].append(dict(path=str(p), sha256=sha(p)))
    r.update(nativeDepthImports=0, privateDepthUsesNativeRasterAddresses=True,
             originalDepthPixelShaderPreserved=True, performanceMeasured=False, wholePipelineReady=False)
    write(BASE/'verification.json', r)
    print('V209 verified: private hardware depth, one-camera draws, unchanged material shaders, bounded readback.')


def deploy():
    configure(); _deploy()
    print('V209 armed; no game launch.')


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
            and r['nativeDepthImports']==0 and r['rasterAddressWidth']==2*r['activeEyeWidth']
            and row['readbackBudgetAvailable'] and {x['eye'] for x in row['results']}=={0,1}
            and all(x.get('comparison',{}).get('available') for x in row['results']))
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
    write(BASE/'native-coordinate-depth-report.json', dict(complete=complete,
        frames=frames, comparisons=comparisons, missingPrograms=missing,
        materialConstants=native['materialConstants'],
        comparison='Original translated path uses native depth; ordered writer uses private depth from observed clears and single-camera draws.',
        performanceMeasured=False, wholePipelineReady=False))
    print('V209 collection complete:', complete)


def restore():
    configure(); _restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
