"""V184: own the six HDR reduction draws on single-eye targets."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_volumetric_history as previous
import afw_compact_volumetric_chain as chain
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v184-hdr-chain'
PRIOR=previous.BASE
SHADOW=chain.SHADOW
NATIVE=chain.NATIVE
CATALOG=chain.CATALOG
trace=previous.trace
read=previous.read
write=previous.write
ROLES={
 '74575925d52b1e609a7ac4f721c5ac5a9654d7d8facac3bc706e02fddfd78d00':'hdr_color',
 '70d0038ddf5a115d2fdda4c657e589df2c13f743be419b2a8e46f6125a3d01b4':'hdr_luminance',
 'd2457159c4cd5ffd24170638f9766dcc4abccfdbbbe31b420c546d598e37ee34':'hdr_reduce',
 '0044c044b54907019fd94087444018f0200f92ae8959a9c8e8b7d6eee4dc8aef':'hdr_adapt'}



def analyze():
    BASE.mkdir(exist_ok=True)
    history=read(PRIOR/'history-owner-report.json')['runs'][0]['worldFrames']
    assert len(history)==2 and all(f['motionComplete'] and f['volumetricComplete'] for f in history)
    assert not history[0]['historyOwned'] and history[1]['historyOwned']
    path=next((PRIOR/'runtime').glob('*/execution.jsonl'));rows=[json.loads(l) for l in path.open()]
    states={r['id']:r for r in rows if r['event']=='state'}
    summary=next(r for r in rows if r['event']=='summary');assert summary['reason']=='complete' and not summary['failed']
    stages=[];earlyExposureReaders=[]
    for f in history:
        slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['frame']==f['frame'])
        exposureIDs={r['resource']:r['target'] for r in slots if r['kind']==0 and r['target'] in (31,33)}
        for r in rows:
            if r['event']!='command' or r['frame']!=f['frame']:continue
            state=states[r['state']];h=(state.get('ps') or {}).get('sha256')
            if h in ROLES:stages.append(dict(role=ROLES[h],command=r,state=state))
            elif h and h!='37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d':
                for b in state['ps']['bindings']:
                    resource=(b.get('view') or {}).get('resource')
                    if b.get('type') in (1,2) and resource in exposureIDs:
                        earlyExposureReaders.append(dict(frame=f['frame'],ordinal=r['ordinal'],shader=h,target=exposureIDs[resource],slot=b['slot']))
    assert len(stages)==12
    write(PRIOR/'interpretation.json',dict(summary=summary,worldFrames=history,performanceMeasured=False,
        conclusions=['Both world frames complete motion and all four volumetric stages.',
        'Second world frame consumes owned light and depth history, with no native temporal seeds.',
        'Small sample differences and sparse outliers remain; whole-image equality is not claimed.']))
    write(BASE/'native-hdr-contract.json',dict(capture=str(path),captureSHA256=sha(path),stages=stages,earlyExposureReaders=earlyExposureReaders,
        exposurePolicy='Prior four-pixel exposure is read by materials before HDR. Only HDR stages and final tonemap may resolve reduced allocations.',
        remainingDependencies=['native four-pixel previous exposure','native bloom filters'],performanceMeasured=False))


def sources():
    BASE.mkdir(exist_ok=True)
    shutil.copytree(PRIOR/'overlay',BASE/'overlay',dirs_exist_ok=True)
    p=BASE/'overlay/ISHDR.hlsl';s=p.read_text()
    old='texCoord = FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(texCoord);'
    assert s.count(old)==1
    s=s.replace(old,'''#if AFW_COMPACT_DOMAIN
            // Work in native pixel coordinates until the final source lookup.
            // The dynamic-resolution clamp must precede compact remapping.
            float eye = texCoord.x >= 0.5 ? 1.0 : 0.0;
            texCoord = clamp(FrameBuffer::DynamicResolutionParams1.xy * texCoord,
                float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * eye, 0),
                float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * (eye + 1), FrameBuffer::DynamicResolutionParams1.y));
#else
            texCoord = FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(texCoord);
#endif''')
    needle='float3 imageColor = clamp(ImageTex.Sample(ImageSampler, texCoord).xyz, 0.0, 50.0);'
    assert s.count(needle)==1
    s=s.replace(needle,'''#if AFW_COMPACT_DOMAIN
        uint compactWidth, compactHeight;
        ImageTex.GetDimensions(compactWidth, compactHeight);
        float nativeWidth = round(1.0 / BlurScale.x); // qualified current CPU upload
        texCoord.x = (texCoord.x * nativeWidth - AFW_COMPACT_EYE * floor(nativeWidth * 0.5)) / compactWidth;
#endif
        '''+needle)
    p.write_text(s)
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
    rows=[json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()];assert len(rows)==4
    for r in rows:
        request=requests[r['ordinal']];h=request['nativeSHA256'];role=ROLES[h]
        assert r['native']['matched'] and r['native']['reproducedSHA256']==h and 'error' not in r
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        p=dict(original=dict(path=request['nativeBytecodeFile'],sha256=h),stage=1,
            cameras=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']],
            recipe=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest())
        p.update(probeRasterPhase=True,connectedRaster=role)
        assert not any(q['original']['sha256']==h for q in job['programs']);job['programs'].append(p)
    tree={}
    for root in (NATIVE,BASE/'overlay'):
        for p in root.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(root).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        b=name.encode();payload+=struct.pack('<I',len(b))+b+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='Six HDR reduction draws on one-eye targets; native previous exposure and bloom remain explicit'
    # V180 already localized scene differences. Keep full-image stage/boundary
    # comparisons without comparing the entire image after every scene draw.
    job['traceColorDraws']=False;job['traceColorFullResolution']=False
    job['connectedHDRReduction']=True
    job['rules'] += [dict(kind=0,target=t,format=26) for t in (26,27,28,29,30,31,33)]
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=previous.TARGETS;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=184;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    binaries={'OCUAFWCompactHDRTests.exe','OpenCompositeInput.dll','OCUAFWCompactManifestTests.exe','OCUAFWCompactVolumetricTests.exe','OCUAFWCompactPostChainTests.exe',
              'OCUAFWCompactSceneTrialTests.exe','OCUAFWCompactDepthChainTests.exe','OCUAFWCompactComputeChainTests.exe'}
    identities={name:sha(INPUT/'build/vs/Release'/name) for name in binaries}
    for device in ('hardware','warp'):
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactHDRTests.exe'),device,str(BASE/'scene-job.json'),str(BASE/f'hdr-chain-{device}.json')],check=True)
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
             'AFWCompactSceneInputs.h','AFWCompactFullscreenPass.h','AFWCompactPostChainTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json')
    assert job['programs'][:len(old['programs'])]==old['programs'] and len(job['programs'])==116
    assert (job['width'],job['height'])==(7294,3647) and job['connectedHDRReduction'] and job['connectedVolumetricHistory']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('manifest','hdr-chain','volumetric','post-chain','scene','scene-r32','depth-chain','compute-chain'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            if prefix=='manifest':
                assert r['programs']==116 and r['createdShaders']==348 and r['productionTrialInitialized'] and r['productionCaptureInitialized']
                assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['controlRejection']=='trial_raster_phase_bank'
            if prefix=='hdr-chain':assert r['nativeIntermediatePoisoned'] and r['tonemapUsesOwnedExposure'] and r['independentNativeOracle'] and len(r['cases'])==4 and r['negativeCases']>=48
            if prefix=='volumetric':assert r['ownedHistoryTested'] and r['nativeHistoryPoisoned'] and len(r['historyCases'])==8
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='compute-chain':assert r['connectedMotionTested'] and r['nativeMotionPoisoned']
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactHDR.h',INPUT/'tests/AFWCompactHDRTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','known-programs.json','capture.request','camera-job.json','camera-results.jsonl',
        'overlay-manifest.json','native-hdr-contract.json','tested-binaries.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]+list((BASE/'camera-bytecode').glob('*.dxbc'))
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V184 verified: sixteen GPU checks, six HDR stages, poisoned native intermediate controls.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=previous.TARGETS,connectedColorFrameLimit=2,connectedVolumetric=True,connectedHDRReduction=True,
        traceColorDraws=False,traceColorFullResolution=False,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V184 armed; no game launch.')


def collect():
    configure();trace.collect()
    runs=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()];frames=[]
        for frame in sorted({r['frame'] for r in rows if r.get('phase')==3}):
            stages=[r for r in rows if r.get('frame')==frame and r['event']=='connected_post' and r['pass'].startswith('hdr_')]
            tone=[r for r in rows if r.get('frame')==frame and r['event']=='connected_post' and r['pass']=='tonemap']
            end=next((r['report'] for r in rows if r.get('frame')==frame and r['event']=='depth_stream_end'),{})
            frames.append(dict(frame=frame,stages=stages,tonemap=tone,streamReport=end,
                complete=len(stages)==6 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages),
                expectedOrder=[r['pass'] for r in stages]==['hdr_color','hdr_luminance','hdr_reduce','hdr_reduce','hdr_reduce','hdr_adapt']))
        runs.append(dict(path=str(path),frames=frames))
    write(BASE/'hdr-chain-report.json',dict(runs=runs,perDrawColorTraceIntentionallyDisabled=True,performanceMeasured=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','sources','compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
