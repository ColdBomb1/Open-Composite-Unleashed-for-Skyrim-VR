"""V218: remove duplicate read-only material draws after independent ownership is established."""
import argparse
import json
import hashlib
import struct
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_material_attachments as previous
from verify_afw_compact_boundaries import INPUT, ROOT, sha

engine = previous.engine
BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v218-material-sole-writer'
PRIOR = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v217-screen-shadow-isolation'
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


def compile_screen():
    BASE.mkdir(exist_ok=True)
    prior=BASE.parent/'v147-owned-pipeline'
    job=read(prior/'shadow-camera-job.json')
    native=Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
    for name,hash in job['sources'].items():
        assert sha(native/name)==hash,name
    job['bytecodeOutput']=str(BASE/'screen-bytecode')
    write(BASE/'screen-compiler-job.json',job)
    overlay=BASE.parent/'v170-native-coordinates/overlay'
    shutil.copyfile(overlay.parent/'overlay-manifest.json',BASE/'screen-overlay-manifest.json')
    exe=INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'
    with (BASE/'screen-compiler-output.txt').open('w') as log:
        subprocess.run([str(exe),str(native),str(overlay),str(BASE/'screen-compiler-job.json'),
            str(BASE/'screen-overlay-manifest.json'),str(BASE/'screen-compiler-results.jsonl')],check=True,stdout=log,stderr=subprocess.STDOUT)
    rows=[json.loads(x) for x in (BASE/'screen-compiler-results.jsonl').read_text().splitlines()]
    assert len(rows)==2 and all(x['native']['matched'] for x in rows)
    write(BASE/'screen-compiler-proof.json',dict(jobSHA256=sha(BASE/'screen-compiler-job.json'),
        resultsSHA256=sha(BASE/'screen-compiler-results.jsonl'),compilerSHA256=sha(exe),nativeSource=str(native),
        overlayManifestSHA256=sha(BASE/'screen-overlay-manifest.json'),
        originalShadersPreserved=True,perEyeReadWriteBounds=True))


def add_screen_programs(job):
    proof=read(BASE/'screen-compiler-proof.json')
    assert proof['jobSHA256']==sha(BASE/'screen-compiler-job.json')
    assert proof['resultsSHA256']==sha(BASE/'screen-compiler-results.jsonl')
    assert proof['compilerSHA256']==sha(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe')
    assert proof['overlayManifestSHA256']==sha(BASE/'screen-overlay-manifest.json')
    inputs=read(BASE/'screen-compiler-job.json')
    for name,hash in inputs['sources'].items():assert sha(Path(proof['nativeSource'])/name)==hash
    rows={x['ordinal']:x for x in map(json.loads,(BASE/'screen-compiler-results.jsonl').read_text().splitlines())}
    result=[]
    for request in inputs['requests']:
        eye=request['ordinal'];row=rows[eye];code=request['nativeSHA256']
        assert row['native']['matched'] and row['native']['reproducedSHA256']==code
        assert any(m['name']=='RIGHT' for m in request['recipe']['macros'])==bool(eye)
        p=Path(request['nativeBytecodeFile']);assert sha(p)==code
        result.append(dict(eye=eye,original=dict(path=str(p),sha256=code)))
    assert {r['eye'] for r in result}=={0,1}
    job['nativeScreenShadowPrograms']=result


def collect_screen():
    events=[];expected={}
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend(dict(run=file.parent.name,**r) for line in file.open()
            if (r:=json.loads(line)).get('event')=='native_screen_shadows_end')
    codes={p['original']['sha256']:p['eye'] for p in read(BASE/'scene-job.json')['nativeScreenShadowPrograms']}
    for file in (BASE/'runtime').glob('*/execution.jsonl'):
        states={};resources={};outputs={}
        for line in file.open():
            r=json.loads(line)
            if r.get('event')=='state':states[r['id']]=r
            if r.get('event')=='resource':resources[r['id']]=r
            if r.get('event')!='command':continue
            st=states[r['state']];name=(st.get('cs')or{}).get('sha256','')
            key=(file.parent.name,r['frame'])
            if name in codes:
                x=expected.setdefault(key,dict(dispatches=[0,0],programs={},materialInputBindings={}))
                x['dispatches'][codes[name]]+=1;x['programs'][name]=x['programs'].get(name,0)+1
                outputs[key]=next(b['view']['resource'] for b in st['cs']['bindings'] if b['type']==4 and b['slot']==0)
            if key in expected and len(st.get('outputs',[]))==8 and all(st['outputs']):
                ps=st.get('ps')or{}
                for b in ps.get('bindings',[]):
                    if (b.get('view')or{}).get('resource')==outputs[key]:
                        label=f"{ps['sha256']}:{b['slot']}"
                        x=expected[key]['materialInputBindings'];x[label]=x.get(label,0)+1
    exact=len(events)==2 and all(e['readbackBudgetAvailable'] and {r['eye'] for r in e['results']}=={0,1}
        and all(r.get('comparison',{}).get('available') and r['comparison']['changedBytes']==0 for r in e['results']) for e in events)
    coverage=len(events)==2 and all((x:=expected.get((e['run'],e['frame'])))
        and all(e['report'][k]==x[k] for k in ('dispatches','programs','materialInputBindings'))
        and all(x['dispatches']) and x['materialInputBindings']
        and not e['report']['failure'] and e['report']['nativeColorSeeds']==0 for e in events)
    shadow=read(BASE/'native-shadow-mask-report.json')
    frames=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        frames.extend(r for line in file.open() if (r:=json.loads(line)).get('event')=='frame_end' and r.get('phase')==3)
    budget=bool(frames) and all(r.get('sampleReadbackBytes',2**64)<=8*1024**3
        and r.get('frameReadbackBytes',2**64)<=6*1024**3 for r in frames)
    write(BASE/'native-screen-shadows-report.json',dict(complete=exact and coverage and shadow['complete'] and budget,
        exact=exact,coverage=coverage,shadowMaskComplete=shadow['complete'],readbackBudgetComplete=budget,
        frames=events,expected=[dict(run=k[0],frame=k[1],**v) for k,v in expected.items()
                              if any((e['run'],e['frame'])==k for e in events)],
        performanceMeasured=False,wholePipelineReady=False))
    print('V218 independent screen shadows complete:',exact and coverage and shadow['complete'] and budget)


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
        note='Independent shadow mask feeds original material shading. R8 screen-space shadows are independently produced.',
        performanceMeasured=False,wholePipelineReady=False))
    print('V218 shadow mask complete:',material_complete and exact and coverage)


def prepare():
    BASE.mkdir(exist_ok=True)
    for name in ('known-programs.json', 'capture.request', 'overlay-manifest.json',
                 'shader-change-proof.json', 'v204-evidence.json', 'v205-raster-evidence.json',
                 'store-compiler-job.json', 'store-compiler-results.jsonl', 'store-overlay-manifest.json',
                 'camera-job.json', 'camera-results.jsonl', 'compiled-shadow.json', 'parser-reference.json',
                 'v215-evidence.json', 'screen-compiler-job.json', 'screen-compiler-results.jsonl',
                 'screen-compiler-proof.json', 'screen-overlay-manifest.json', 'provider-constants-job.json',
                 'native-repeat-job.json', 'native-repeat-source.json'):
        source, target = PRIOR/name, BASE/name
        if target.exists():
            assert sha(target) == sha(source), name
        else:
            shutil.copyfile(source, target)
    for name in ('overlay', 'store-overlay', 'store-bytecode'):
        if not (BASE/name).exists():
            shutil.copytree(PRIOR/name, BASE/name)
    isolation = read(PRIOR/'screen-shadow-isolation-report.json')
    assert isolation['diagnosticComplete']
    evidence = read(PRIOR/'material-depth-lifecycle-report.json')
    assert all(evidence[k] for k in ('depthComplete','materialComplete',
        'materialDepthInputsComplete','shadowInputsComplete','copyLifecycleComplete'))
    shadow=read(PRIOR/'native-shadow-mask-report.json')
    screen=read(PRIOR/'native-screen-shadows-report.json')
    assert shadow['shadowExact'] and shadow['shadowCoverageComplete']
    assert screen['coverage'] and screen['readbackBudgetComplete'] and not screen['exact']
    write(BASE/'v217-evidence.json',dict(source=str(PRIOR/'native-screen-shadows-report.json'),
        sha256=sha(PRIOR/'native-screen-shadows-report.json'),independentDepthExact=True,
        isolationSource=str(PRIOR/'screen-shadow-isolation-report.json'),isolationSHA256=sha(PRIOR/'screen-shadow-isolation-report.json'),
        isolationComplete=True,
        regularShadowMaskExact=True,screenShadowExact=False,
        changedPixels=[[r['comparison']['changedPixels'] for r in f['results']] for f in screen['frames']],
        performanceMeasured=False))
    job = read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V218 independent material sole writer; read-only material skips translated replay, with audited second-frame shadow-input control',
               nativeScreenShadowAudit=True, nativeScreenShadowMaterialControl=True, nativeMaterialSoleWriter=True,
               nativeCoordinateMaterials=True, nativeMaterialOwnedDepthInputs=True, nativeShadowMask=True, nativeScreenShadows=True, traceColorDraws=False, traceColorFullResolution=False)
    job.pop('traceColorTargets', None)
    assert job['nativeCoordinateDepth'] and job['nativeDepthOnly'] and job['connectedOwnedDepth']
    assert set(job['comparisonColorTargets']) == TARGETS
    add_shadow_programs(job)
    add_screen_programs(job)
    formats={26:4,34:4,28:4,24:4,56:2}
    sizes={r['target']:formats[r['format']] for r in job['rules'] if r['kind']==0 and r['target'] in job['connectedColorTargets']}
    frame_bytes=job['width']*job['height']*(2*sum(sizes.values())+8*3+2+(8 if job.get('connectedAlphaHistory') else 0))*job['connectedColorFrameLimit']
    assert frame_bytes<=6*1024**3
    write(BASE/'readback-budget.json',dict(frameComparisonBytes=frame_bytes,frameLimit=6*1024**3,
        sampleLimit=8*1024**3,shadowAuditLimitPerFrame=2*1024**3,
        note='Shadow input checks cover every dispatch; two native repeats per eye occur on the first dispatch only. Separate frame, sample and shadow-audit budgets.'))
    write(BASE/'scene-job.json', job)
    write(BASE/'implementation-notes.json', dict(
        purpose='Make the independent native-address material producer the sole writer for certified read-only draws; preserve the local depth prepass and auxiliary paths.',
        originalMaterialShader=True, singleCameraPerPrivateImage=True,
        originalMaterialShaders=True, independentMaterialDepthInputs=True,
        independentMaterialColorInputs='First frame uses owned R8; second frame intentionally samples the native R8 solely as a diagnostic control.',
        nativeScreenShadowAudit=True,nativeScreenShadowMaterialControl='second captured world frame only',
        nativeRepeatOutputsUsedForRendering=False,
        depthCopyLineage='Root and copied snapshots derive exclusively from the independent depth owner.',
        preclearDepthCopies='Tracked as uninitialized, never imported from native; complete valid replacement required before reading.',
        compactIncomingColorSeeds=True, nativeColorSeeds=0,
        nativeAddressColorStorage=True, downstreamColorStorage='compact',
        translatedReadOnlyMaterialDrawsRemoved=True, translatedDepthAndAuxiliaryGeometryRetained=True, performanceMeasured=False,
        wholePipelineReady=False,
        limitations=['Full-width private address storage is a correctness bridge, not the final storage optimization.',
                     'Final combined live single-eye pipeline still needs independent end-to-end validation.',
                     'Native displayed reference remains. Local translated prepass and auxiliary geometry remain; certified read-only material draws are not replayed.']))
    return job


def configure():
    engine.BASE=BASE; engine.PRIOR=PRIOR; engine.prepare=prepare; engine.configure=configure; engine.verify=verify
    engine.JOB_CHANGES={'nativeMaterialSoleWriter'}
    engine.CHANGED={'AFWNativeCoordinateDepth.h','AFWNativeCoordinateMaterials.h','AFWNativeExecutionCapture.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactManifestTests.cpp','afw_screen_shadow_isolation.py'}
    engine.trace.BASE=BASE; engine.trace.PRIOR=PRIOR
    engine.trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    engine.trace.prepare=prepare; engine.trace.configure=configure
    engine.trace.color.TARGETS=engine.trace.TARGETS
    engine.trace.mixed.BASE=BASE; engine.trace.census.VERSION=218
    engine.trace.census.ARTIFACT=BASE; engine.trace.census.verify=verify


def tests():
    configure(); prepare()
    targets=sorted({Path(name).stem for name in read(PRIOR/'tested-binaries.json')}|{'OCUAFWNativeShadowRepeatTests'})
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT/'build/vs'), '--config', 'Release',
                        '--target', *targets, '--parallel', '6'], check=True,
                       stdout=log, stderr=subprocess.STDOUT)
    previous.previous._tests()
    subprocess.run(['cmake','--build',str(INPUT/'build/vs'),'--config','Release',
        '--target','OCUAFWCompactShadowDispatchTests','--parallel','4'],check=True)
    exe=INPUT/'build/vs/Release/OCUAFWCompactShadowDispatchTests.exe'
    for device in ('hardware','warp'):
        with (BASE/f'provider-constants-{device}.txt').open('w') as log:
            subprocess.run([str(exe),device,str(BASE/'provider-constants-job.json'),
                str(BASE.parent/'v147-owned-pipeline/shadow-camera-results.jsonl'),
                str(BASE/f'provider-constants-{device}.json')],check=True,stdout=log,stderr=subprocess.STDOUT)
    tested=read(BASE/'tested-binaries.json');tested[exe.name]=sha(exe)
    repeat=INPUT/'build/vs/Release/OCUAFWNativeShadowRepeatTests.exe'
    for device in ('hardware','warp'):
        with (BASE/f'native-repeat-{device}.txt').open('w') as log:
            subprocess.run([str(repeat),device,str(BASE/'native-repeat-job.json'),str(BASE/f'native-repeat-{device}.json')],check=True,stdout=log,stderr=subprocess.STDOUT)
    tested[repeat.name]=sha(repeat);write(BASE/'tested-binaries.json',tested)
    with (BASE/'route-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_material_sole_writer.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'route-collector-tests.json',dict(passed=True,testCases=5))


def verify():
    configure(); previous.previous._verify()
    for device in ('hardware', 'warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['nativeMaterialSoleWriterTested'] and r['nativeScreenShadowAuditTested'] and r['nativeScreenShadowControlTested']
        assert r['nativeDepthSliceTested'] and r['ownedDepthConsumersTested'] and r['nativeMaterialAttachmentsTested'] and r['nativeMaterialDepthInputsTested'] and r['preclearMaterialDepthInputsTested'] and r['nativeShadowMaskTested'] and r['nativeScreenShadowsTested']
        assert not read(BASE/f'scene-r32-{device}.json')['nativeMaterialAttachmentsTested']
        assert read(BASE/f'manifest-{device}.json')['createdDepthSlices']==63
        assert read(BASE/f'manifest-{device}.json')['createdShadowShaders']==6
        assert read(BASE/f'manifest-{device}.json')['createdScreenShadowShaders']==2
    old=read(PRIOR/'scene-job.json'); new=read(BASE/'scene-job.json')
    assert new['programs']==old['programs'] and new['comparisonPrograms']==old['comparisonPrograms']
    r=read(BASE/'verification.json')
    assert read(BASE/'route-collector-tests.json')==dict(passed=True,testCases=5)
    for p in (BASE/'route-collector-tests.json',Path(__file__).with_name('test_afw_material_sole_writer.py')):
        r['assets'].append(dict(path=str(p),sha256=sha(p)))
    for p in (Path(__file__), INPUT/'src/AFWNativeShadowMask.h', INPUT/'src/AFWNativeScreenShadows.h',
              INPUT/'src/AFWCompactShadowDispatch.h', INPUT/'src/vendor/AFWBendDispatch.h',
              INPUT/'tests/AFWCompactShadowDispatchTests.cpp', INPUT/'tests/AFWNativeShadowRepeatTests.cpp'):
        dst=BASE/'source-snapshots'/p.name;shutil.copyfile(p,dst)
        r['sourceFiles'].append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    for name in ('v215-evidence.json','implementation-notes.json','camera-job.json','camera-results.jsonl','compiled-shadow.json','parser-reference.json','screen-compiler-job.json','screen-compiler-results.jsonl','screen-compiler-proof.json','screen-overlay-manifest.json','readback-budget.json','v217-evidence.json','native-repeat-job.json','native-repeat-hardware.json','native-repeat-warp.json'):
        p=BASE/name;r['assets'].append(dict(path=str(p),sha256=sha(p)))
    assert read(BASE/'parser-reference.json')['passed']
    evidence=read(BASE/'v217-evidence.json')
    assert sha(Path(evidence['isolationSource']))==evidence['isolationSHA256']
    assert read(Path(evidence['isolationSource']))['diagnosticComplete']
    r['assets'].append(dict(path=evidence['isolationSource'],sha256=evidence['isolationSHA256']))
    assert new['nativeMaterialOwnedDepthInputs'] and new['nativeShadowMask']
    assert new['nativeMaterialSoleWriter'] and new['nativeScreenShadowAudit'] and new['nativeScreenShadowMaterialControl']
    assert all(read(BASE/f'manifest-{device}.json')['nativeMaterialSoleWriterPolicyTested'] for device in ('hardware','warp'))
    assert all(read(BASE/f'manifest-{device}.json')['screenShadowAuditPolicyTested'] for device in ('hardware','warp'))
    for program in new['nativeShadowPrograms']:
        for asset in [program['original'],*program['cameras']]:
            assert sha(Path(asset['path']))==asset['sha256']
            r['assets'].append(dict(path=asset['path'],sha256=asset['sha256']))
    for program in new['nativeScreenShadowPrograms']:
        asset=program['original'];r['assets'].append(dict(path=asset['path'],sha256=asset['sha256']))
    for name in ('provider-constants-job.json','provider-constants-hardware.json','provider-constants-warp.json','readback-budget.json','v217-evidence.json','native-repeat-job.json','native-repeat-hardware.json','native-repeat-warp.json'):
        asset=BASE/name;r['assets'].append(dict(path=str(asset),sha256=sha(asset)))
    reference=BASE.parent/'v147-owned-pipeline/shadow-camera-results.jsonl'
    r['assets'].append(dict(path=str(reference),sha256=sha(reference)))
    for line in reference.read_text().splitlines():
        for variant in json.loads(line)['variants']:
            r['assets'].append(dict(path=variant['bytecodeFile'],sha256=variant['sha256']))
    for device in ('hardware','warp'):
        result=read(BASE/f'provider-constants-{device}.json')
        assert result['passed'] and result['capturedDispatches']==24 and not result['debugWarnings']
        repeat=read(BASE/f'native-repeat-{device}.json')
        assert repeat['passed'] and not repeat['debugWarnings'] and repeat['commands']==12
        assert repeat['unmodifiedNativeShader'] and repeat['immutableIdenticalInputs']
        assert any(r['changedBytes'] for r in repeat['comparisons'])
    origin=read(BASE/'native-repeat-source.json')
    assert sha(Path(origin['source']))==origin['sha256'] and origin['commands']==12
    r['assets'].append(dict(path=str(BASE/'native-repeat-source.json'),sha256=sha(BASE/'native-repeat-source.json')))
    r.update(nativeMaterialSoleWriter=True,freshValidationReports=r['freshValidationReports']+5,nativeScreenShadowAudit=True,nativeScreenShadowMaterialControl=True,nativeScreenShadows=True,nativeCoordinateMaterials=True,nativeMaterialOwnedDepthInputs=True,nativeShadowMask=True,
        shadowCompilerMatched=True,nativeShadowProgramCount=2,nativeDepthImports=0,performanceMeasured=False,wholePipelineReady=False)
    write(BASE/'verification.json',r)
    print('V218 verified: independent shadow inputs, exact material/depth regression fixtures and current provider dispatch witnesses.')


def deploy():
    configure(); previous.previous._deploy()
    print('V218 armed; no game launch.')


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
        and not f['report']['materialNativeScreenInputBindings'] for f in frames))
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
        diagnosticNativeMaterialControl=job['nativeScreenShadowMaterialControl'],
        note='Independent R8 production runs in both frames. Only the second captured world frame uses native R8 for offscreen material validation; its reads are explicitly counted. Full independent exactness is not inferred from the control.',
        performanceMeasured=False,wholePipelineReady=False))
    collect_shadow(complete)
    collect_screen()
    print('V218 material/depth collection complete:',complete)
    collect_isolation()
    collect_material_routes()



def collect_isolation():
    events=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        events.extend(dict(run=file.parent.name,**r) for line in file.open()
                      if (r:=json.loads(line)).get('event')=='native_screen_shadow_audit')
    screen=read(BASE/'native-screen-shadows-report.json')
    material=read(BASE/'material-depth-lifecycle-report.json')
    expected={(r['run'],r['frame']):r for r in screen['expected']}
    auditCoverage=len(expected)==2 and len(events)==sum(sum(r['dispatches']) for r in expected.values())
    for key,frame in expected.items():
        rows=[r for r in events if (r['run'],r['frame'])==key]
        for eye in (0,1):
            eyeRows=[r for r in rows if r['eye']==eye]
            auditCoverage &= sorted(r['ordinal'] for r in eyeRows)==list(range(frame['dispatches'][eye]))
    depthExact=bool(events) and all(r['depth'].get('available') and r['depth']['changedBytes']==0 for r in events)
    repeats=[r for r in events if r['repeats']]
    repeatAvailable=len(repeats)==4 and all(r.get(name,{}).get('available') for r in repeats for name in ('repeatA_vs_repeatB','native_vs_repeatA'))
    nativeVaries=repeatAvailable and any(r['repeatA_vs_repeatB']['changedBytes'] for r in repeats)
    controls=[f for f in screen['frames'] if f['report']['diagnosticNativeMaterialControl']]
    assert len(controls)<=1
    colorTargets=TARGETS-{7}
    controlExact=False
    if len(controls)==1:
        control=controls[0];rows=[c for c in material['colors'] if c['frame']==control['frame'] and c['run']==control['run'] and c.get('boundary')=='first_consumer']
        controlExact=len(rows)==1 and {(r['target'],r['eye']) for r in rows[0]['results'] if r['target'] in colorTargets and r.get('comparison',{}).get('available') and r['comparison']['changedBytes']==0}=={(t,e) for t in colorTargets for e in (0,1)}
        controlExact &= control['report']['nativeMaterialControlReads']==control['report']['materialReads']>0
    readbacks=all(f['report']['auditReadbackBytes']<=2*1024**3 for f in screen['frames'])
    required=('depthComplete','materialComplete','materialDepthInputsComplete','consumersComplete','shadowInputsComplete','copyLifecycleComplete')
    shadow=read(BASE/'native-shadow-mask-report.json')
    first=[f for f in screen['frames'] if not f['report']['diagnosticNativeMaterialControl']]
    isolated=len(first)==1 and first[0]['report']['nativeMaterialControlReads']==0
    passed=(auditCoverage and screen['coverage'] and depthExact and nativeVaries and controlExact
            and isolated and readbacks and shadow['shadowExact'] and shadow['shadowCoverageComplete']
            and all(material[k] for k in required))
    write(BASE/'screen-shadow-isolation-report.json',dict(diagnosticComplete=bool(passed),
        auditCoverage=bool(auditCoverage),activeEyeDepthExact=depthExact,nativeRepeatVariation=bool(nativeVaries),
        materialControlExact=bool(controlExact),readbackBudgetComplete=readbacks,
        screenShadowExact=screen['exact'],materialAllFramesExact=material['materialColorsExact'],
        audits=events,performanceMeasured=False,wholePipelineReady=False,
        note='The second world frame substitutes the native R8 input only into offscreen material validation. Independent R8 production still runs. This is a diagnostic control, not a production fallback or an exact independent-output claim.'))
    print('V218 shadow isolation diagnostic complete:',bool(passed))


def collect_material_routes():
    events=[]
    for source in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        with source.open() as infile:
            events.extend(dict(run=source.parent.name,**r) for line in infile
                          if (r:=json.loads(line)).get('event')=='native_material_route_end')
    material=read(BASE/'material-depth-lifecycle-report.json')
    isolation=read(BASE/'screen-shadow-isolation-report.json')
    expected={(r['run'],r['frame']):r for r in material['expectedMaterials']}
    read_only={key:dict(draws=0,programs={}) for key in expected}
    for source in (BASE/'runtime').glob('*/execution.jsonl'):
        states={}
        with source.open() as infile:
            for line in infile:
                row=json.loads(line)
                if row.get('event')=='state':states[row['id']]=row
                key=(source.parent.name,row.get('frame'))
                if row.get('event')!='command' or key not in read_only or row.get('kind') not in (2,3):continue
                state=states[row['state']]
                if len(state.get('outputs',[]))!=8 or not all(state['outputs']):continue
                policy=state.get('depthStencil')
                assert policy is not None, 'Missing independent native depth/stencil policy capture'
                if policy['depthEnabled'] and policy['depthWriteMask']!=0:continue
                if policy['stencilEnabled'] and policy['stencilWriteMask']!=0 and (policy['frontOperations']!=[1,1,1] or policy['backOperations']!=[1,1,1]):continue
                entry=read_only[key];entry['draws']+=1
                shader=state['ps']['sha256'];entry['programs'][shader]=entry['programs'].get(shader,0)+1
    coverage=(len(events)==len(expected)==2
              and {(e['run'],e['frame']) for e in events}==set(expected))
    for event in events:
        key=(event['run'],event['frame']);actual=event['report'];native=expected.get(key);selected=read_only.get(key)
        coverage &= bool(native and selected and selected['draws']>0)
        if not native or not selected:continue
        coverage &= (actual['materialDraws']==actual['nativeOwnerCommittedDraws']==native['draws']
                     and actual['delegatedReadOnlyDraws']==selected['draws']
                     and actual['delegatedPrograms']==selected['programs']
                     and actual['retainedDepthWritingDraws']==native['draws']-selected['draws'])
    complete=bool(coverage and isolation['diagnosticComplete']
                  and not material['missingPrograms'] and material['comparisons'])
    write(BASE/'material-sole-writer-report.json',dict(complete=complete,routeCoverage=bool(coverage),
        independentInputControlsComplete=isolation['diagnosticComplete'],frames=events,
        expected=[dict(run=k[0],frame=k[1],**v) for k,v in read_only.items()],
        translatedMaterialDrawsRemoved=sum(e['report']['delegatedReadOnlyDraws'] for e in events),
        performanceMeasured=False,wholePipelineReady=False,
        note='Only duplicate translated read-only material draws are removed. Native reference and translated depth/auxiliary rendering remain.'))
    print('V218 sole material writer complete:',complete)


def restore():
    configure(); previous.previous._restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('compile_screen','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
