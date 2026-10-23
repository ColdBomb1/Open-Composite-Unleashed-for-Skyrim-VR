"""V181: connect volumetric application and both bilateral blur stages."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_manifest_preflight as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v181-volumetric-chain'
PRIOR=previous.BASE
SHADOW=previous.PRIOR
NATIVE=previous.previous.NATIVE
CATALOG=previous.previous.CATALOG
trace=previous.trace
read=previous.read
write=previous.write
ROLES={
 'b41509b62ae8ef25d57831119792d52718847c77d6c24d3c04911be3eed5d81d':'volumetric_apply',
 '8925048969d683bfffac58d2b6e2fd048b8c58847bae6fa66418759b57dd7128':'volumetric_blur_h',
 '49d07b2de10aac48e585707a0a5e4558a14ccd4c0a297dc4974cd6a63be9950f':'volumetric_blur_v'}


def analyze():
    dense=read(PRIOR/'color-trace-report.json')['frames'];checks=read(PRIOR/'color-trace-boundary-check.json')['checks']
    assert len(dense)==1 and len(checks)==14 and all(r['countsMatch'] for r in checks)
    assert dense[0]['failures']==0 and all(r['samples']==3647*3647 and r['nonfinite']==0 for r in dense[0]['records'])
    post=read(PRIOR/'post-chain-report.json')['runs'][0]['frames'];assert len(post)==2
    assert all(f['bothPostComparisonsAvailable'] and not f['failures'] and len(f['postEvents'])==7 for f in post)
    summary=[]
    for f in post:
        roles=[]
        for r in f['postEvents']:
            roles.append(dict(role=r['pass'],nativeSeeds=r['nativeSeedInputs'],eyes=[dict(eye=q['eye'],
                changedPixels=q['comparison']['changedPixels'],linearHDR=q['comparison'].get('linearHDRDifference'),
                unorm=q['comparison'].get('unormDifference')) for q in r['results']]))
        summary.append(dict(frame=f['frame'],roles=roles))
    write(PRIOR/'interpretation.json',dict(captureInitialized=True,denseRecords=len(dense[0]['records']),
        fullResolutionSamplesPerRecord=3647*3647,nonfiniteSamples=0,all14IndependentBoundaryCountsMatch=True,
        allSevenPostStagesCompletedInBothFrames=True,post=summary,wholePipelineReady=False,performanceMeasured=False,
        conclusions=[
            'The four added material shaders now load and all post stages complete; V179 initialization failure is resolved.',
            'Left material targets 68/70/71/73 remain exact. Boundary and right raster differences remain; do not claim whole-image equality.',
            'Refraction amplifies changed-pixel counts; previous V174 isolated fixtures already show sampling/quantization contributes. Sparse large upstream outliers remain.',
            'Native current-frame volumetric application and blur remain an explicit dependency. Continue by connecting this branch, not demanding equality to native cross-eye border defects.']))
    path=next((PRIOR/'runtime').glob('*/execution.jsonl'));rows=[json.loads(l) for l in path.open()]
    states={r['id']:r for r in rows if r['event']=='state'};resources={r['id']:r for r in rows if r['event']=='resource'}
    frames=sorted({r['frame'] for r in rows if r['event']=='frame_begin' and r['phase']==3});report=[]
    for frame in frames:
        slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['frame']==frame)
        by_resource={s['resource']:dict(kind=s['kind'],target=s['target']) for s in slots}
        for r in rows:
            if r['event']!='command' or r['frame']!=frame:continue
            state=states[r['state']];shader=state.get('cs') or state.get('ps') or {};h=shader.get('sha256')
            if h not in ROLES:continue
            refs=[]
            for binding in shader['bindings']:
                view=binding.get('view')
                if view:
                    rid=view['resource'];desc=resources[rid]
                    refs.append(dict(slot=binding['slot'],type=binding.get('type'),identity=by_resource.get(rid),
                        width=desc.get('width'),height=desc.get('height'),format=desc.get('format'),resource=rid))
            report.append(dict(frame=frame,ordinal=r['ordinal'],role=ROLES[h],command=r,state=state,resources=refs))
    assert len(report)==6
    BASE.mkdir(exist_ok=True)
    write(BASE/'native-volumetric-contract.json',dict(capture=str(path),captureSHA256=sha(path),stages=report,
        remainingNativeDependencies=['3D light volume','previous light image','previous depth','geometry motion seed'],
        performanceMeasured=False))


def sources():
    BASE.mkdir(exist_ok=True)
    for item in read(SHADOW/'overlay-manifest.json')['overlayFiles']:
        src=SHADOW/'overlay'/item['path'];assert sha(src)==item['sha256']
        dst=BASE/'overlay'/item['path'];dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(src,dst)
    name='ISApplyVolumetricLighting.hlsl';s=(NATIVE/name).read_text()
    old='float vl = g_IntensityX_TemporalY.x * VLTex.SampleLevel(VLSampler, float3(input.TexCoord, repartition), 0).x;'
    assert old in s
    s=s.replace(old,'''// The 3D lighting volume remains a declared native input. Only its
    // lookup uses packed UV; all current/previous 2D images are one-eye images.
    float2 volumeUV = input.TexCoord;
    float2 noisePosition = input.Position.xy;
#if AFW_COMPACT_DOMAIN
    volumeUV.x = (volumeUV.x + AFW_COMPACT_EYE) * 0.5;
#if AFW_COMPACT_EYE == 1
    uint width, height;
    DepthTex.GetDimensions(width, height);
    noisePosition.x += width - 1; // compensate the right-eye raster origin
#endif
#endif
    float vl = g_IntensityX_TemporalY.x * VLTex.SampleLevel(VLSampler, float3(volumeUV, repartition), 0).x;''')
    s=s.replace('0.125 * input.Position.xy','0.125 * noisePosition')
    (BASE/'overlay'/name).write_text(s)
    write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job=read(SHADOW/'camera-job.json');catalog=read(CATALOG/'all-replay-job.json');job['requests']=[]
    for h in ROLES:
        r=next(r for r in catalog['requests'] if r['nativeSHA256']==h)
        path=CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc';assert sha(path)==h
        r['nativeBytecodeFile']=str(path);job['requests'].append(r)
    job['bytecodeOutput']=str(BASE/'camera-bytecode');write(BASE/'camera-job.json',job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'overlay'),
        str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)


def prepare():
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in read(BASE/'camera-job.json')['requests']}
    rows=[json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()];assert len(rows)==3
    for r in rows:
        request=requests[r['ordinal']];h=request['nativeSHA256'];role=ROLES[h];pixel=role=='volumetric_apply'
        assert r['native']['matched'] and r['native']['reproducedSHA256']==h and 'error' not in r
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        p=dict(original=dict(path=request['nativeBytecodeFile'],sha256=h),stage=1 if pixel else 2,
            cameras=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']],
            recipe=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest())
        if pixel:p.update(probeRasterPhase=True,connectedRaster=role)
        else:
            p['connectedCompute']=role
            assert all(v['sha256']==h for v in r['variants']), 'Native blur bytecode must be unchanged'
        assert not any(q['original']['sha256']==h for q in job['programs']);job['programs'].append(p)
    tree={}
    for root in (NATIVE,BASE/'overlay'):
        for p in root.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(root).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        b=name.encode();payload+=struct.pack('<I',len(b))+b+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='Connected compact volumetric apply and H/V blur; native 3D volume, previous light/depth and geometry motion remain explicit dependencies'
    # V180 already localized scene differences. Keep full-image stage/boundary
    # comparisons without comparing the entire image after every scene draw.
    job['traceColorDraws']=False;job['traceColorFullResolution']=False
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=181;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    binaries={'OpenCompositeInput.dll','OCUAFWCompactManifestTests.exe','OCUAFWCompactVolumetricTests.exe','OCUAFWCompactPostChainTests.exe',
              'OCUAFWCompactSceneTrialTests.exe','OCUAFWCompactDepthChainTests.exe','OCUAFWCompactComputeChainTests.exe'}
    identities={name:sha(INPUT/'build/vs/Release'/name) for name in binaries}
    for device in ('hardware','warp'):
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactManifestTests.exe'),device,
            str(BASE/'scene-job.json'),str(SHADOW/'scene-job.json'),str(BASE/f'manifest-{device}.json')],check=True)
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactVolumetricTests.exe'),device,
            str(BASE/'scene-job.json'),str(BASE/f'volumetric-{device}.json')],check=True)
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactPostChainTests.exe'),device,
            str(BASE/'scene-job.json'),str(BASE/f'post-chain-{device}.json')],check=True)
        for exe,args in (
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-r32-{device}.json','r32']),
            ('OCUAFWCompactDepthChainTests.exe',[device,BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe',[device,BASE/f'compute-chain-{device}.json',NATIVE,BASE/'overlay',BASE.parent/'v167-connected-raster-phase/overlay'])):
            subprocess.run([str(INPUT/'build/vs/Release'/exe),*map(str,args)],check=True)
    assert identities=={name:sha(INPUT/'build/vs/Release'/name) for name in binaries}
    write(BASE/'tested-binaries.json',identities)


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployment=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status']=='deployed':
        originals={x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p=Path(item['path']);old=originals.get(str(p))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(p)==deployment['candidateInputSHA256' if p.suffix=='.dll' else 'testIniSHA256']
            else:assert sha(p)==item['sha256']
        assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==trace.census.ORIGINAL_CS
    installed=installed_sources()
    changed={'CMakeLists.txt','AFWCompactPostContracts.h','AFWCompactSceneTrial.h','AFWCompactDepthStream.h',
             'AFWCompactSceneComparison.h','AFWCompactPostChainTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json')
    assert job['programs'][:len(old['programs'])]==old['programs'] and len(job['programs'])==112
    assert (job['width'],job['height'])==(7294,3647) and job['noiseCoordinateCorrection'] and job['boundedShadowReads']
    assert not job['traceColorDraws'] and not job['traceColorFullResolution']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    previous_overlay={x['path']:x['sha256'] for x in read(SHADOW/'overlay-manifest.json')['overlayFiles']}
    current_overlay={x['path']:x['sha256'] for x in read(BASE/'overlay-manifest.json')['overlayFiles']}
    assert set(current_overlay)-set(previous_overlay)=={'ISApplyVolumetricLighting.hlsl'}
    assert all(current_overlay[n]==h for n,h in previous_overlay.items())
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('manifest','volumetric','post-chain','scene','scene-r32','depth-chain','compute-chain'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            if prefix=='manifest':
                assert r['programs']==112 and r['createdShaders']==336 and r['productionTrialInitialized'] and r['productionCaptureInitialized']
                assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['controlRejection']=='trial_raster_phase_bank'
            if prefix=='volumetric':
                assert len(r['cases'])==8 and r['negativeCases']>=24 and r['finalCompositeConnected'] and r['missingProducerRejected']
                assert r['nativeIntermediatePoisoned'] and r['historyInputsExplicit'] and r['unchangedBlurBytecode']
                assert all(e['interiorMax']==0 for case in r['cases'] for stage in case['checks'] for e in stage['eyes'])
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='compute-chain':assert r['connectedComputeChainTested'] and r['negativeCases']>=9
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactVolumetricBlur.h',INPUT/'tests/AFWCompactVolumetricTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','known-programs.json','capture.request','camera-job.json','camera-results.jsonl',
        'overlay-manifest.json','native-volumetric-contract.json','tested-binaries.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]+list((BASE/'camera-bytecode').glob('*.dxbc'))
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V181 verified: 14 GPU checks; compact application, both blurs and final composite; native history and volume remain explicit.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS,connectedColorFrameLimit=2,connectedVolumetric=True,
        traceColorDraws=False,traceColorFullResolution=False,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V181 armed; no game launch.')


def collect():
    configure();trace.collect()
    runs=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()];frames=[]
        for frame in sorted({r['frame'] for r in rows if r['event']=='connected_post'}):
            stages=[r for r in rows if r.get('frame')==frame and
                ((r['event']=='connected_post' and r['pass'].startswith('volumetric_')) or
                 (r['event']=='connected_compute' and r['kernel'].startswith('volumetric_')))]
            frames.append(dict(frame=frame,stages=stages,
                complete=len(stages)==4 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages)))
        runs.append(dict(path=str(path),frames=frames))
    write(BASE/'volumetric-chain-report.json',dict(runs=runs,perDrawColorTraceIntentionallyDisabled=True,performanceMeasured=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','sources','compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
