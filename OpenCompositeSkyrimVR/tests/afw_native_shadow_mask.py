"""V215: produce the native shadow mask from independent per-eye depth and feed material shading."""
import argparse
import json
import hashlib
import struct
from pathlib import Path
import shutil
import subprocess

import afw_native_material_attachments as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

engine = previous.engine
BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v215-native-shadow-mask'
PRIOR = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v214-material-depth-lifecycle'
read, write = engine.read, engine.write
TARGETS = previous.TARGETS


def depth_copy_lifecycle(folder):
    """Derive copy/read ordering from the native command log, independently of owner counters."""
    results = []
    for source in (folder/'runtime').glob('*/execution.jsonl'):
        states = {}
        current = None
        lineage = {}
        pending = set()
        for line in source.open():
            row = json.loads(line)
            event = row.get('event')
            if event == 'state':
                states[row['id']] = row
            if event == 'native_targets':
                root = next((s['resource'] for s in row['slots'] if s['kind'] == 1 and s['target'] == 0), None)
                current = dict(run=source.parent.name, frame=row['frame'], root=root, rootInitialized=False,
                               deferredCopies=0, resolvedDeferredCopies=0, copyEvents=0,
                               materialReads=0, uninitializedMaterialReads=[], uninitializedShaderReads=[], transitions=[])
                results.append(current)
                lineage = {root: False} if root is not None else {}
                pending = set()
            if current is None or row.get('frame') != current['frame']:
                continue
            if event == 'resource_operation':
                destination = (row.get('view') or {}).get('resource') or row.get('destination')
                origin = row.get('source')
                if destination == current['root'] and row['operation'] == 'ClearDepthStencilView' and row['flags'] & 3 == 3:
                    lineage[destination] = True
                    current['rootInitialized'] = True
                    current['transitions'].append(dict(order=row['order'], event='root_initialized'))
                elif row['operation'] == 'CopyResource' and origin in lineage and destination != current['root']:
                    valid = lineage[origin]
                    if valid:
                        current['copyEvents'] += 1
                        if destination in pending:
                            current['resolvedDeferredCopies'] += 1
                            pending.remove(destination)
                    else:
                        current['deferredCopies'] += 1
                        pending.add(destination)
                    lineage[destination] = valid
                    current['transitions'].append(dict(order=row['order'], event='depth_copy',
                                                       source=origin, destination=destination, initialized=valid))
            if event == 'command':
                state = states.get(row['state'], {})
                material = len(state.get('outputs', [])) == 8 and all(state['outputs'])
                for stage in ('vs', 'ps', 'cs'):
                    for binding in (state.get(stage) or {}).get('bindings', []):
                        resource = (binding.get('view') or {}).get('resource')
                        if resource not in lineage:
                            continue
                        if material and stage == 'ps':
                            current['materialReads'] += 1
                        if not lineage[resource]:
                            witness = dict(order=row['order'], stage=stage, slot=binding['slot'], resource=resource)
                            current['uninitializedShaderReads'].append(witness)
                            if material and stage == 'ps':
                                current['uninitializedMaterialReads'].append(witness)
            current['pendingCopies'] = len(pending)
    return results


SHADOW_VS='1168fdccf1f19f4fa8877ce509d11b47bc1e08b16fb4e666c2c449f3dfb88da3'
SHADOW_PS='d373b8d7d3bdc78b9faf42b4f89efb3ac2a17203f7d8c7931a3517b20913be9d'

def add_shadow_programs(job):
    catalog=read(BASE.parent/'v132-native-catalog/20261002-175833-526307/all-replay-job.json')
    known=read(PRIOR/'known-programs.json')['bytecodeFiles']
    rows=[json.loads(line) for line in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==1
    row=rows[0]
    assert row['native']['matched'] and row['native']['reproducedSHA256']==SHADOW_VS
    assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in row['variants'])
    extras=[]
    for code,stage in ((SHADOW_VS,0),(SHADOW_PS,1)):
        request=next(r for r in catalog['requests'] if r['nativeSHA256']==code)
        original=dict(path=known[code],sha256=code);assert sha(Path(original['path']))==code
        cameras=([dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in row['variants']] if stage==0 else [original,original])
        extras.append(dict(original=original,cameras=cameras,stage=stage,nativeRasterCoordinates=stage==0,
            recipe=hashlib.sha256(json.dumps(request['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest()))
    job['nativeShadowPrograms']=extras
    source=Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
    tree={}
    for folder in (source,BASE.parent/'v170-native-coordinates/overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    blob=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();blob+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['nativeShadowSourceTree']=hashlib.sha256(blob).hexdigest()
    proof=dict(cameraJobSHA256=sha(BASE/'camera-job.json'),resultsSHA256=sha(BASE/'camera-results.jsonl'),
        overlayManifestSHA256=sha(BASE.parent/'v170-native-coordinates/overlay-manifest.json'),
        nativeShadowSourceTree=job['nativeShadowSourceTree'],
        compilerSHA256=sha(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'))
    assert read(BASE/'compiled-shadow.json')==proof, 'Shadow compiler inputs or output changed; recompile before continuing.'


def expected_shadow(folder):
    expected={}
    for path in (folder/'runtime').glob('*/execution.jsonl'):
        states={};targets={}
        for line in path.open():
            r=json.loads(line)
            if r.get('event')=='state':states[r['id']]=r
            if r.get('event')=='native_targets':
                targets[r['frame']]=next(s['resource'] for s in r['slots'] if s['kind']==0 and s['target']==18)
            if r.get('event')!='command' or r['frame'] not in targets:continue
            state=states[r['state']];target=targets[r['frame']]
            x=expected.setdefault((path.parent.name,r['frame']),dict(draws=0,programs={},depthInputBindings={},materialInputBindings={}))
            shader=state.get('ps') or {};name=shader.get('sha256','')
            if any(o and o.get('resource')==target for o in state.get('outputs',[])):
                x['draws']+=1;x['programs'][name]=x['programs'].get(name,0)+1
                for b in shader.get('bindings',[]):
                    if (b.get('view') or {}).get('format')==46:
                        key=f"{name}:{b['slot']}";x['depthInputBindings'][key]=x['depthInputBindings'].get(key,0)+1
            if len(state.get('outputs',[]))==8 and all(state['outputs']):
                for b in shader.get('bindings',[]):
                    if (b.get('view') or {}).get('resource')==target:
                        key=f"{name}:{b['slot']}";x['materialInputBindings'][key]=x['materialInputBindings'].get(key,0)+1
    return expected


def collect_shadow(material_complete):
    events=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in path.open():
            row=json.loads(line)
            if row.get('event')=='native_shadow_mask_end':events.append(dict(run=path.parent.name,**row))
    expected=expected_shadow(BASE)
    exact=len(events)==2 and all(e['readbackBudgetAvailable'] and {r['eye'] for r in e['results']}=={0,1}
        and all(r.get('comparison',{}).get('available') and r['comparison']['changedBytes']==0 for r in e['results']) for e in events)
    coverage=len(events)==2 and all((x:=expected.get((e['run'],e['frame']))) and x['draws']>=2
        and all(x[k]==e['report'][k] for k in ('draws','programs','depthInputBindings','materialInputBindings'))
        and not e['report']['failure'] and not e['report']['nativeColorSeeds']
        and e['report']['ready'] and sum(x['materialInputBindings'].values())>0 for e in events)
    write(BASE/'native-shadow-mask-report.json',dict(complete=material_complete and exact and coverage,
        materialDepthComplete=material_complete,shadowExact=exact,shadowCoverageComplete=coverage,
        frames=events,expected=[dict(run=k[0],frame=k[1],**v) for k,v in expected.items()
                              if any((e['run'],e['frame'])==k for e in events)],
        note='Independent shadow mask feeds original material shading. R8 screen-space shadows remain native.',
        performanceMeasured=False,wholePipelineReady=False))
    print('V215 shadow mask complete:',material_complete and exact and coverage)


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
    evidence = read(PRIOR/'material-depth-lifecycle-report.json')
    assert evidence['complete']
    write(BASE/'v214-evidence.json',dict(source=str(PRIOR/'material-depth-lifecycle-report.json'),
        sha256=sha(PRIOR/'material-depth-lifecycle-report.json'),complete=True,performanceMeasured=False))
    job = read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V215 independent native-coordinate shadow mask feeding material shading',
               nativeCoordinateMaterials=True, nativeMaterialOwnedDepthInputs=True, nativeShadowMask=True, traceColorDraws=False, traceColorFullResolution=False)
    job.pop('traceColorTargets', None)
    assert job['nativeCoordinateDepth'] and job['nativeDepthOnly'] and job['connectedOwnedDepth']
    assert set(job['comparisonColorTargets']) == TARGETS
    add_shadow_programs(job)
    write(BASE/'scene-job.json', job)
    write(BASE/'implementation-notes.json', dict(
        purpose='Produce the native shadow mask from owned depth with one camera per image and feed it to unchanged material shaders.',
        originalMaterialShader=True, singleCameraPerPrivateImage=True,
        originalMaterialShaders=True, independentMaterialDepthInputs=True, independentMaterialColorInputs='shadow mask owned; R8 screen-space shadows still native',
        depthCopyLineage='Root and copied snapshots derive exclusively from the independent depth owner.',
        preclearDepthCopies='Tracked as uninitialized, never imported from native; complete valid replacement required before reading.',
        compactIncomingColorSeeds=True, nativeColorSeeds=0,
        nativeAddressColorStorage=True, downstreamColorStorage='compact',
        translatedGeometryRetainedForComparison=True, performanceMeasured=False,
        wholePipelineReady=False,
        limitations=['Full-width private address storage is a correctness bridge, not the final storage optimization.',
                     'R8 screen-space shadow provider still needs independent ownership.',
                     'Old geometry remains as a comparison path; its colors are replaced at material-consumer boundaries.']))
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'nativeShadowMask','nativeShadowPrograms','nativeShadowSourceTree'}
    engine.CHANGED={'AFWNativeCoordinateDepth.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure
    engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=215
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
        assert r['nativeDepthSliceTested'] and r['ownedDepthConsumersTested'] and r['nativeMaterialAttachmentsTested'] and r['nativeMaterialDepthInputsTested'] and r['preclearMaterialDepthInputsTested'] and r['nativeShadowMaskTested']
        assert not read(BASE/f'scene-r32-{device}.json')['nativeMaterialAttachmentsTested']
        assert read(BASE/f'manifest-{device}.json')['createdDepthSlices']==63
        assert read(BASE/f'manifest-{device}.json')['createdShadowShaders']==6
    old=read(PRIOR/'scene-job.json'); new=read(BASE/'scene-job.json')
    assert new['programs']==old['programs'] and new['comparisonPrograms']==old['comparisonPrograms']
    r=read(BASE/'verification.json')
    for p in (Path(__file__), INPUT/'src/AFWNativeShadowMask.h'):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    for name in ('v214-evidence.json','implementation-notes.json','camera-job.json','camera-results.jsonl','compiled-shadow.json','parser-reference.json'):
        p=BASE/name;r['assets'].append(dict(path=str(p),sha256=sha(p)))
    assert read(BASE/'parser-reference.json')['passed']
    assert new['nativeMaterialOwnedDepthInputs'] and new['nativeShadowMask']
    for program in new['nativeShadowPrograms']:
        for asset in [program['original'],*program['cameras']]:
            assert sha(Path(asset['path']))==asset['sha256']
            r['assets'].append(dict(path=asset['path'],sha256=asset['sha256']))
    r.update(nativeCoordinateMaterials=True,nativeMaterialOwnedDepthInputs=True,nativeShadowMask=True,
        shadowCompilerMatched=True,nativeShadowProgramCount=2,nativeDepthImports=0,performanceMeasured=False,wholePipelineReady=False)
    write(BASE/'verification.json',r)
    print('V215 verified: original shadow-mask shaders, independent depth and exact material regression fixtures.')


def deploy():
    configure(); previous.previous._deploy()
    print('V215 armed; no game launch.')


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
    lifecycle = depth_copy_lifecycle(BASE)
    lifecycleOK = len(frames) == 2 and all(
        len(matches := [x for x in lifecycle if (x['run'], x['frame']) == (f['run'], f['frame'])]) == 1
        and matches[0]['deferredCopies'] > 0 and matches[0]['materialReads'] > 0
        and not matches[0]['uninitializedMaterialReads']
        and all(matches[0][key] == f['report']['materialDepthInputs'].get(key)
                for key in ('deferredCopies', 'resolvedDeferredCopies', 'copyEvents', 'pendingCopies'))
        for f in frames)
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
    shadowInputsOK=(len(frames)==2 and all(f['report'].get('ownedShadowMask')
        and all(key.endswith(':45') for key in f['report']['materialNativeScreenInputBindings']) for f in frames))
    complete=depthOK and materialOK and materialColorOK and ownedInputsOK and lifecycleOK and consumerOK and shadowInputsOK and bool(comparisons) and not missing
    write(BASE/'material-depth-lifecycle-report.json',dict(complete=complete,
        depthComplete=depthOK,materialComplete=materialOK,materialColorsExact=materialColorOK,
        materialDepthInputsComplete=ownedInputsOK,consumersComplete=consumerOK,shadowInputsComplete=shadowInputsOK,
        copyLifecycleComplete=lifecycleOK,copyLifecycle=lifecycle,
        frames=frames,materials=materials,consumers=consumers,streams=streams,
        colors=grouped['color_sequence'],comparisons=native['comparisons'],missingPrograms=missing,
        materialConstants=native['materialConstants'],
        expectedMaterials=[dict(run=k[0],frame=k[1],**v) for k,v in expected.items()
                           if any((m['run'],m['frame'])==k for m in materials)],
        note='Completeness requires exact material outputs after uninitialized pre-clear copies are replaced. R8 screen-space shadows remain native; the whole pipeline is not independent yet.',
        performanceMeasured=False,wholePipelineReady=False))
    collect_shadow(complete)
    print('V215 material/depth collection complete:',complete)


def restore():
    configure(); previous.previous._restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
