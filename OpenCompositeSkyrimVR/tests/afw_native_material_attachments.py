"""V212: preserve native material raster addresses and feed compact consumers."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_owned_depth_consumers as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

engine = previous.engine
BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v212-native-material-attachments'
PRIOR = previous.BASE
read, write = engine.read, engine.write
TARGETS = previous.TARGETS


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
    evidence = read(PRIOR/'owned-depth-consumers-report.json')
    assert evidence['depthComplete'] and not evidence['consumersComplete']
    write(BASE/'v211-evidence.json', dict(
        source=str(PRIOR/'owned-depth-consumers-report.json'),
        sha256=sha(PRIOR/'owned-depth-consumers-report.json'),
        depthComplete=True, consumersComplete=False,
        failures=[dict(frame=s['frame'], failures=s['report']['failures']) for s in evidence['streams']],
        performanceMeasured=False))
    job = read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V212 one-camera native-address material attachments feed compact postprocessing',
               nativeCoordinateMaterials=True, traceColorDraws=False, traceColorFullResolution=False)
    job.pop('traceColorTargets', None)
    assert job['nativeCoordinateDepth'] and job['nativeDepthOnly'] and job['connectedOwnedDepth']
    assert set(job['comparisonColorTargets']) == TARGETS
    write(BASE/'scene-job.json', job)
    write(BASE/'implementation-notes.json', dict(
        purpose='Separate raster coverage errors from the downstream compact postprocessing chain.',
        originalMaterialShader=True, singleCameraPerPrivateImage=True,
        originalNativeMaterialInputs=True, independentMaterialInputs=False,
        compactIncomingColorSeeds=True, nativeColorSeeds=0,
        nativeAddressColorStorage=True, downstreamColorStorage='compact',
        translatedGeometryRetainedForComparison=True, performanceMeasured=False,
        wholePipelineReady=False,
        limitations=['Full-width private address storage is a correctness bridge, not the final storage optimization.',
                     'Original material provider inputs still need explicit independent ownership.',
                     'Old geometry remains as a comparison path; its colors are replaced at material-consumer boundaries.']))
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'nativeCoordinateMaterials', 'traceColorDraws', 'traceColorFullResolution', 'traceColorTargets'}
    engine.CHANGED={'AFWCompactSceneTrial.h', 'AFWCompactDepthStream.h', 'AFWNativeCoordinateDepth.h',
                    'AFWCompactSceneTrialTests.cpp'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure
    engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=212
    engine.trace.census.ARTIFACT=BASE; engine.trace.census.verify=verify


def tests():
    configure(); prepare()
    targets=sorted({Path(name).stem for name in read(PRIOR/'tested-binaries.json')})
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT/'build/vs'), '--config', 'Release',
                        '--target', *targets, '--parallel', '6'], check=True,
                       stdout=log, stderr=subprocess.STDOUT)
    previous._tests()


def verify():
    configure(); previous._verify()
    for device in ('hardware', 'warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['nativeDepthSliceTested'] and r['ownedDepthConsumersTested'] and r['nativeMaterialAttachmentsTested']
        assert not read(BASE/f'scene-r32-{device}.json')['nativeMaterialAttachmentsTested']
        assert read(BASE/f'manifest-{device}.json')['createdDepthSlices']==63
    old=read(PRIOR/'scene-job.json'); new=read(BASE/'scene-job.json')
    assert new['programs']==old['programs'] and new['comparisonPrograms']==old['comparisonPrograms']
    r=read(BASE/'verification.json')
    for p in (Path(__file__), INPUT/'src/AFWNativeCoordinateMaterials.h'):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    for name in ('v211-evidence.json','implementation-notes.json'):
        p=BASE/name;r['assets'].append(dict(path=str(p),sha256=sha(p)))
    r.update(nativeCoordinateMaterials=True,nativeDepthImports=0,performanceMeasured=False,wholePipelineReady=False)
    write(BASE/'verification.json',r)
    print('V212 verified: native-address material attachments, original material shaders, compact downstream consumers.')


def deploy():
    configure(); previous._deploy()
    print('V212 armed; no game launch.')


def collect():
    configure(); previous._collect()
    native=read(BASE/'native-stores-report.json')
    grouped={name:[] for name in ('native_coordinate_depth_end','native_coordinate_materials_end',
                                 'owned_depth_consumers_end','depth_stream_end','color_sequence')}
    for source in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in source.open():
            row=json.loads(line)
            if row.get('event') in grouped:grouped[row['event']].append(dict(run=source.parent.name,**row))
    frames=grouped['native_coordinate_depth_end'];materials=grouped['native_coordinate_materials_end']
    consumers=grouped['owned_depth_consumers_end']
    streams=[s for s in grouped['depth_stream_end'] if s['report'].get('ownedMainDepth')]
    expected={}
    for source in (BASE/'runtime').glob('*/execution.jsonl'):
        states={}
        for line in source.open():
            row=json.loads(line)
            if row.get('event')=='state':states[row['id']]=row
            if row.get('event')!='command' or row.get('kind') not in (2,3):continue
            state=states.get(row['state'],{})
            if not (len(state.get('outputs',[]))==8 and all(state['outputs'])):continue
            key=(source.parent.name,row['frame'])
            entry=expected.setdefault(key,dict(draws=0,programs={}))
            entry['draws']+=1; name=state.get('ps',{}).get('sha256','')
            entry['programs'][name]=entry['programs'].get(name,0)+1
    def exact(row):
        return (row['readbackBudgetAvailable'] and {x['eye'] for x in row['results']}=={0,1}
                and all(x.get('comparison',{}).get('available') and x['comparison']['changedBytes']==0 for x in row['results']))
    depthOK=(len(frames)==2 and all(exact(f) and f['report']['ready'] and not f['report']['failure']
             and f['report']['depthOnlyShaders'] and not f['report']['nativeDepthImports']
             and not f['report']['nativeScreenInputBindings'] and f['report']['materialDraws']>0
             and f['report']['materialPrograms']==expected.get((f['run'],f['frame']),{}).get('programs') for f in frames))
    materialOK=(len(materials)==2 and all(not m['report']['failure'] and m['report']['draws']>0
                and m['report']['consumerFlushes']>0 and m['report']['nativeColorSeeds']==0
                and m['report']['draws']==expected.get((m['run'],m['frame']),{}).get('draws') for m in materials))
    consumerOK=(len(consumers)==2 and all(exact(c) for c in consumers) and len(streams)==2
                and all(s['report']['mainValid'] and not s['report']['failures']
                        and not s['report']['ownedDepthFailed'] and s['report']['ownedDepthShaderReads']>0
                        and s['report']['connectedComputeDispatches']>0 and s['report']['fullscreenDraws']>0 for s in streams))
    def comparisonOK(c):
        return (c.get('bothEyesExercised') and not c.get('connectedFailure')
                and all({e['eye'] for e in c.get(mode,[])}=={0,1}
                        and all({i['sourceTarget']['target'] for i in e['images']
                                 if i.get('available') and i['sourceTarget']['kind']==0}==TARGETS
                                for e in c[mode]) for mode in ('results','connectedResults')))
    comparisons=[c for c in native['comparisons'] if c['event']=='comparison']
    missing=sorted({c['ps'] for c in read(BASE/'scene-job.json')['cases']}
                   -{c['ps'] for c in comparisons if comparisonOK(c)})
    complete=depthOK and materialOK and consumerOK and bool(comparisons) and not missing
    write(BASE/'native-material-attachments-report.json',dict(complete=complete,
        depthComplete=depthOK,materialComplete=materialOK,consumersComplete=consumerOK,
        frames=frames,materials=materials,consumers=consumers,streams=streams,
        colors=grouped['color_sequence'],comparisons=native['comparisons'],missingPrograms=missing,
        materialConstants=native['materialConstants'],
        expectedMaterials=[dict(run=k[0],frame=k[1],**v) for k,v in expected.items()
                           if any((m['run'],m['frame'])==k for m in materials)],
        note='Material provider inputs remain native; completeness is not proof of a fully independent pipeline.',
        performanceMeasured=False,wholePipelineReady=False))
    print('V212 collection complete:',complete)


def restore():
    configure(); previous._restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
