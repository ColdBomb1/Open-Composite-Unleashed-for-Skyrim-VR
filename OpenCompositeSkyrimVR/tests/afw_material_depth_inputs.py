"""V213: bind independently produced depth snapshots to original material shaders."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_native_material_attachments as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

engine = previous.engine
BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v213-material-depth-inputs'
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
    evidence = read(PRIOR/'native-material-attachments-report.json')
    assert evidence['complete'] and evidence['consumersComplete']
    write(BASE/'v212-evidence.json', dict(
        source=str(PRIOR/'native-material-attachments-report.json'),
        sha256=sha(PRIOR/'native-material-attachments-report.json'),
        depthComplete=True, consumersComplete=True,
        failures=[dict(frame=s['frame'], failures=s['report']['failures']) for s in evidence['streams']],
        performanceMeasured=False))
    job = read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V213 independent depth snapshots feed native-address material shaders',
               nativeCoordinateMaterials=True, nativeMaterialOwnedDepthInputs=True, traceColorDraws=False, traceColorFullResolution=False)
    job.pop('traceColorTargets', None)
    assert job['nativeCoordinateDepth'] and job['nativeDepthOnly'] and job['connectedOwnedDepth']
    assert set(job['comparisonColorTargets']) == TARGETS
    write(BASE/'scene-job.json', job)
    write(BASE/'implementation-notes.json', dict(
        purpose='Remove native depth from material inputs while preserving copy timing and native pixel addresses.',
        originalMaterialShader=True, singleCameraPerPrivateImage=True,
        originalMaterialShaders=True, independentMaterialDepthInputs=True, independentMaterialColorInputs=False,
        depthCopyLineage='Root and copied snapshots derive exclusively from the independent depth owner.',
        compactIncomingColorSeeds=True, nativeColorSeeds=0,
        nativeAddressColorStorage=True, downstreamColorStorage='compact',
        translatedGeometryRetainedForComparison=True, performanceMeasured=False,
        wholePipelineReady=False,
        limitations=['Full-width private address storage is a correctness bridge, not the final storage optimization.',
                     'Shadow mask and screen-space shadow providers still need independent ownership.',
                     'Old geometry remains as a comparison path; its colors are replaced at material-consumer boundaries.']))
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'nativeMaterialOwnedDepthInputs'}
    engine.CHANGED={'AFWCompactSceneTrial.h', 'AFWNativeCoordinateDepth.h',
                    'AFWCompactSceneTrialTests.cpp'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure
    engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=213
    engine.trace.census.ARTIFACT=BASE; engine.trace.census.verify=verify


def tests():
    configure(); prepare()
    targets=sorted({Path(name).stem for name in read(PRIOR/'tested-binaries.json')})
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT/'build/vs'), '--config', 'Release',
                        '--target', *targets, '--parallel', '6'], check=True,
                       stdout=log, stderr=subprocess.STDOUT)
    previous.previous._tests()


def verify():
    configure(); previous.previous._verify()
    for device in ('hardware', 'warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['nativeDepthSliceTested'] and r['ownedDepthConsumersTested'] and r['nativeMaterialAttachmentsTested'] and r['nativeMaterialDepthInputsTested']
        assert not read(BASE/f'scene-r32-{device}.json')['nativeMaterialAttachmentsTested']
        assert read(BASE/f'manifest-{device}.json')['createdDepthSlices']==63
    old=read(PRIOR/'scene-job.json'); new=read(BASE/'scene-job.json')
    assert new['programs']==old['programs'] and new['comparisonPrograms']==old['comparisonPrograms']
    r=read(BASE/'verification.json')
    for p in (Path(__file__), INPUT/'src/AFWNativeDepthInputs.h'):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    for name in ('v212-evidence.json','implementation-notes.json'):
        p=BASE/name;r['assets'].append(dict(path=str(p),sha256=sha(p)))
    assert new['nativeMaterialOwnedDepthInputs']
    r.update(nativeCoordinateMaterials=True,nativeMaterialOwnedDepthInputs=True,nativeDepthImports=0,performanceMeasured=False,wholePipelineReady=False)
    write(BASE/'verification.json',r)
    print('V213 verified: original material shaders read independent depth snapshots at native pixel addresses.')


def deploy():
    configure(); previous.previous._deploy()
    print('V213 armed; no game launch.')


def collect():
    configure(); previous.previous._collect()
    native=read(BASE/'native-stores-report.json')
    job=read(BASE/'scene-job.json')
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
        states={};resources={}
        for line in source.open():
            row=json.loads(line)
            if row.get('event')=='resource':resources[row['id']]=row
            if row.get('event')=='state':states[row['id']]=row
            if row.get('event')!='command' or row.get('kind') not in (2,3):continue
            state=states.get(row['state'],{})
            if not (len(state.get('outputs',[]))==8 and all(state['outputs'])):continue
            key=(source.parent.name,row['frame'])
            entry=expected.setdefault(key,dict(draws=0,programs={},depthBindings={}))
            entry['draws']+=1; name=state.get('ps',{}).get('sha256','')
            entry['programs'][name]=entry['programs'].get(name,0)+1
            for binding in state.get('ps',{}).get('bindings',[]):
                view=binding.get('view') or {}
                resource=resources.get(view.get('resource'),{})
                if (resource.get('format')==44 and resource.get('width')==job['width']
                        and resource.get('height')==job['height']):
                    label=f"{name}:{binding['slot']}"
                    entry['depthBindings'][label]=entry['depthBindings'].get(label,0)+1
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
    ownedInputsOK=(len(frames)==2 and all(f['report'].get('ownedMaterialDepthInputs')
        and not f['report']['materialDepthInputs']['failure']
        and f['report']['materialDepthInputs']['nativeDepthImports']==0
        and f['report']['materialDepthInputs']['copyEvents']>0
        and f['report']['materialDepthInputs']['reads']>0
        and f['report']['materialOwnedDepthInputBindings']==expected.get((f['run'],f['frame']),{}).get('depthBindings')
        and not (set(f['report']['materialNativeScreenInputBindings'])
                 & set(f['report']['materialOwnedDepthInputBindings'])) for f in frames))
    consumerOK=(len(consumers)==2 and all(exact(c) for c in consumers) and len(streams)==2
                and all(s['report']['mainValid'] and not s['report']['failures']
                        and not s['report']['ownedDepthFailed'] and s['report']['ownedDepthShaderReads']>0
                        and s['report']['connectedComputeDispatches']>0 and s['report']['fullscreenDraws']>0 for s in streams))
    # V212 established byte-exact non-motion material colors. Keep that bar
    # when substituting owned inputs; successful dispatch alone is insufficient.
    colorTargets=TARGETS-{7}
    colorFrames=[c for c in grouped['color_sequence'] if c.get('boundary')=='first_consumer']
    materialColorOK=(len(colorFrames)==2 and all(
        {(x['target'],x['eye']) for x in c['results'] if x['target'] in colorTargets
         and x.get('comparison',{}).get('available') and x['comparison']['changedBytes']==0}
        =={(target,eye) for target in colorTargets for eye in (0,1)} for c in colorFrames))
    def comparisonOK(c):
        return (c.get('bothEyesExercised') and not c.get('connectedFailure')
                and all({e['eye'] for e in c.get(mode,[])}=={0,1}
                        and all({i['sourceTarget']['target'] for i in e['images']
                                 if i.get('available') and i['sourceTarget']['kind']==0}==TARGETS
                                for e in c[mode]) for mode in ('results','connectedResults')))
    comparisons=[c for c in native['comparisons'] if c['event']=='comparison']
    missing=sorted({c['ps'] for c in read(BASE/'scene-job.json')['cases']}
                   -{c['ps'] for c in comparisons if comparisonOK(c)})
    complete=depthOK and materialOK and materialColorOK and ownedInputsOK and consumerOK and bool(comparisons) and not missing
    write(BASE/'material-depth-inputs-report.json',dict(complete=complete,
        depthComplete=depthOK,materialComplete=materialOK,materialColorsExact=materialColorOK,
        materialDepthInputsComplete=ownedInputsOK,consumersComplete=consumerOK,
        frames=frames,materials=materials,consumers=consumers,streams=streams,
        colors=grouped['color_sequence'],comparisons=native['comparisons'],missingPrograms=missing,
        materialConstants=native['materialConstants'],
        expectedMaterials=[dict(run=k[0],frame=k[1],**v) for k,v in expected.items()
                           if any((m['run'],m['frame'])==k for m in materials)],
        note='Material depth reads are owned; shadow providers remain native. This is not yet a fully independent pipeline.',
        performanceMeasured=False,wholePipelineReady=False))
    print('V213 collection complete:',complete)


def restore():
    configure(); previous.previous._restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
