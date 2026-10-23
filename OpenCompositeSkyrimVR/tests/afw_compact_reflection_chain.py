"""V186: normal reduction, SSR and both native Gaussian filters in one-eye images."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_bloom_chain as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v186-reflection-chain'
PRIOR=previous.BASE
NATIVE=previous.NATIVE
SHADOW=previous.SHADOW
CATALOG=previous.CATALOG
trace=previous.trace
read=previous.read
write=previous.write
RASTER={
    '51e4483d6724f6c01829e62e4b751443460f7941a480df55df027ebd6c52d933':'normal_downsample',
    'a83fb7eb2c79c46934786a38bca56986837c07a5677bd3ec5fff1e21ebd5d6c9':'ssr_raytrace',
    '61004d645ac1634bead7e0c049d8e4c3bffef0ff83725237e624cfa23932c867':'fog_reflections'}
COMPUTE={
    '514b24ca90c4e4cd804981e4fb027e05c0227e4b3c3fe52e34d3a99d86494bd2':'ssr_blur_h',
    '7f319d9761ae91b57a8a039b619d94a95458e8cb9d914928708dc2b54d3d7edc':'ssr_blur_v'}


def analyze():
    BASE.mkdir(exist_ok=True)
    old=read(PRIOR/'bloom-chain-report.json');assert len(old['runs'])==1
    frames=old['runs'][0]['frames']
    assert len(frames)==2 and all(f['complete'] and f['expectedOrder'] and not f['streamReport']['failures'] for f in frames)
    path=next((PRIOR/'runtime').glob('*/execution.jsonl'));rows=[json.loads(l) for l in path.open()]
    states={r['id']:r for r in rows if r['event']=='state'}
    summary=next(r for r in rows if r['event']=='summary');assert summary['reason']=='complete' and not summary['failed']
    stages=[]
    for r in rows:
        if r['event']!='command' or r['frame'] not in [f['frame'] for f in frames]:continue
        s=states[r['state']];h=(s.get('ps') or {}).get('sha256') or (s.get('cs') or {}).get('sha256')
        if h not in RASTER and h not in COMPUTE:continue
        stages.append(dict(role=(RASTER|COMPUTE)[h],command=r,state=s))
    assert len(stages)==10
    write(BASE/'native-reflection-contract.json',dict(capture=str(path),captureSHA256=sha(path),stages=stages,
        explicitRemainingInputs=['native previous alpha color3','water color/history','four-pixel prior exposure','external shared effects'],
        performanceMeasured=False))
    write(PRIOR/'interpretation.json',dict(summary=summary,worldFrames=frames,performanceMeasured=False,
        conclusions=['Both bloom filters and tonemapping consumed connected compact inputs in both world frames.',
        'No stream or allocation failure. Numeric differences remain; this establishes connectivity, not exact visual equality.']))


def sources():
    BASE.mkdir(exist_ok=True);shutil.copytree(PRIOR/'overlay',BASE/'overlay',dirs_exist_ok=True)
    # Preserve native UV arithmetic before converting the final sample into
    # the owned input. Odd reduced widths retain the shared middle column.
    p=BASE/'overlay/ISDownsample.hlsl';original=PRIOR/'overlay'/p.name
    s=(original if original.exists() else NATIVE/p.name).read_text()
    old='float4 sourceColor = SourceTex.Sample(SourceSampler, texCoord);'
    assert s.count(old)==1
    # FrameBuffer's compact helper cannot be used on still-packed input UVs.
    s=s.replace('texCoord = FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(texCoord);', '''
#if AFW_COMPACT_DOMAIN
        texCoord = clamp(FrameBuffer::DynamicResolutionParams1.xy * texCoord,
            float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * AFW_COMPACT_EYE, 0),
            float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * (AFW_COMPACT_EYE + 1), FrameBuffer::DynamicResolutionParams1.y));
        texCoord.x = texCoord.x * 2 - AFW_COMPACT_EYE;
#else
        texCoord = FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(texCoord);
#endif''')
    p.write_text(s)
    p=BASE/'overlay/ISReflectionsRayTracing.hlsl';s=p.read_text()
    s=s.replace('PS_OUTPUT main(PS_INPUT input)\n{','''PS_OUTPUT main(PS_INPUT input)
{
#if AFW_COMPACT_DOMAIN
    // Full native viewport, clipped to one eye: keep its sample grid.
    input.TexCoord.x = input.TexCoord.x * 2 - AFW_COMPACT_EYE;
#endif''')
    old='NormalTex.Sample(NormalSampler, screenPosition)';assert s.count(old)==1
    s=s.replace(old,'''NormalTex.Sample(NormalSampler,
#if AFW_COMPACT_DOMAIN
        AFWReflectionNormalUV(screenPosition)
#else
        screenPosition
#endif
    )''')
    marker='PS_OUTPUT main(PS_INPUT input)'
    s=s.replace(marker,'''#if AFW_COMPACT_DOMAIN
float2 AFWReflectionNormalUV(float2 localUV)
{
    uint fullEyeWidth, fullHeight, reducedWidth, reducedHeight;
    ColorTex.GetDimensions(fullEyeWidth, fullHeight);
    NormalTex.GetDimensions(reducedWidth, reducedHeight);
    localUV.x = ((localUV.x + AFW_COMPACT_EYE) * 0.5 * fullEyeWidth
        - AFW_COMPACT_EYE * floor(fullEyeWidth * 0.5)) / reducedWidth;
    return localUV;
}
#endif

'''+marker)
    p.write_text(s)
    p=BASE/'overlay/ISSAOComposite.hlsl';s=p.read_text()
    old='''            // V171: the SSR branch remains an explicitly native packed input.
            float2((screenPosition.x + AFW_COMPACT_EYE) * 0.5, screenPosition.y)'''
    assert s.count(old)==1
    s=s.replace(old,'            AFWReflectionUV(screenPosition)')
    marker='PS_OUTPUT main(PS_INPUT input)'
    assert s.count(marker)==1
    s=s.replace(marker,'''#if AFW_COMPACT_DOMAIN
float2 AFWReflectionUV(float2 localUV)
{
    uint fullEyeWidth, fullHeight, reducedWidth, reducedHeight;
    sourceTex.GetDimensions(fullEyeWidth, fullHeight);
    SSRSourceTex.GetDimensions(reducedWidth, reducedHeight);
    localUV.x = ((localUV.x + AFW_COMPACT_EYE) * 0.5 * fullEyeWidth
        - AFW_COMPACT_EYE * floor(fullEyeWidth * 0.5)) / reducedWidth;
    return localUV;
}
#endif

'''+marker);p.write_text(s)
    write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job=read(SHADOW/'camera-job.json');catalog=read(CATALOG/'all-replay-job.json')
    job['requests']=[]
    for h in RASTER:
        r=next(r for r in catalog['requests'] if r['nativeSHA256']==h)
        r['nativeBytecodeFile']=str(CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc')
        job['requests'].append(r)
    job['bytecodeOutput']=str(BASE/'camera-bytecode');write(BASE/'camera-job.json',job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'overlay'),
        str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)


def prepare():
    job=read(PRIOR/'scene-job.json');rows=[json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==3
    for r in rows:
        h=r['native']['reproducedSHA256'];assert h in RASTER and r['native']['matched'] and 'error' not in r
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        p=next((p for p in job['programs'] if p['original']['sha256']==h),None)
        if p is None:
            p=dict(original=dict(path=str(CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc'),sha256=h),stage=1)
            job['programs'].append(p)
        p.update(cameras=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']],
            recipe=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest(),
            probeRasterPhase=True,connectedRaster=RASTER[h])
    known=read(PRIOR/'known-programs.json')['bytecodeFiles']
    for h,role in COMPUTE.items():
        path=known[h];assert sha(Path(path))==h
        asset=dict(path=path,sha256=h)
        job['programs'].append(dict(original=asset,cameras=[asset,asset],stage=2,recipe=h,connectedCompute=role))
    tree={}
    for root in (NATIVE,BASE/'overlay'):
        for p in root.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(root).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        b=name.encode();payload+=struct.pack('<I',len(b))+b+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='Connected compact normal reduction, SSR, native Gaussian filters and fog consumption; previous alpha is explicitly native history'
    job['connectedReflections']=True
    for target,fmt in ((6,28),(109,10),(110,10),(111,10)):
        if not any(r['kind']==0 and r['target']==target for r in job['rules']):job['rules'].append(dict(kind=0,target=target,format=fmt))
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=previous.previous.previous.TARGETS;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=186;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    names=['OpenCompositeInput.dll','OCUAFWCompactReflectionTests.exe','OCUAFWCompactManifestTests.exe',
        'OCUAFWCompactHDRTests.exe','OCUAFWCompactVolumetricTests.exe','OCUAFWCompactPostChainTests.exe',
        'OCUAFWCompactSceneTrialTests.exe','OCUAFWCompactDepthChainTests.exe','OCUAFWCompactComputeChainTests.exe']
    ids={n:sha(INPUT/'build/vs/Release'/n) for n in names}
    for device in ('hardware','warp'):
        jobs=[('OCUAFWCompactReflectionTests.exe',[BASE/'scene-job.json',BASE/f'reflections-{device}.json']),
            ('OCUAFWCompactManifestTests.exe',[BASE/'scene-job.json',SHADOW/'scene-job.json',BASE/f'manifest-{device}.json']),
            ('OCUAFWCompactHDRTests.exe',[BASE/'scene-job.json',BASE/f'bloom-chain-{device}.json']),
            ('OCUAFWCompactVolumetricTests.exe',[BASE/'scene-job.json',BASE/f'volumetric-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe',[previous.PRIOR/'scene-job.json',BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[BASE/f'scene-r32-{device}.json','r32']),
            ('OCUAFWCompactDepthChainTests.exe',[BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe',[BASE/f'compute-chain-{device}.json',NATIVE,BASE/'overlay',BASE.parent/'v167-connected-raster-phase/overlay'])]
        for exe,args in jobs:subprocess.run([str(INPUT/'build/vs/Release'/exe),device,*map(str,args)],check=True)
    assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in names};write(BASE/'tested-binaries.json',ids)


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
        'AFWCompactSceneInputs.h','AFWCompactConnectedCompute.h','AFWCompactSceneComparison.h'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json');assert len(job['programs'])==len(old['programs'])+4
    assert all(p==q for p,q in zip(job['programs'],old['programs']) if p['original']['sha256'] not in RASTER)
    assert (job['width'],job['height'])==(7294,3647) and job['connectedReflections']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('reflections','manifest','bloom-chain','volumetric','post-chain','scene','scene-r32','depth-chain','compute-chain'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path);assert r['passed'] and r['debugWarnings']==0
            if prefix=='manifest':assert r['programs']==len(job['programs']) and r['createdShaders']==3*len(job['programs']) and r['productionCaptureInitialized'] and r['manifestSHA256']==sha(BASE/'scene-job.json')
            if prefix=='reflections':assert r['independentNativeOracle'] and r['nativeInputsPoisoned'] and r['gaussianBordersTested'] and r['fogUsesOwnedReflection'] and r['invalidReflectionRejected'] and r['reflectiveHits']>100 and r['negativeCases']>=12
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactReflections.h',INPUT/'tests/AFWCompactReflectionTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','camera-job.json','camera-results.jsonl',
        'overlay-manifest.json','native-reflection-contract.json','tested-binaries.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]+list((BASE/'camera-bytecode').glob('*.dxbc'))
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V186 verified: connected reflections plus inherited HDR, bloom, scene and history checks.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS,connectedColorFrameLimit=2,connectedReflections=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json');print('V186 armed; no game launch.')


def collect():
    configure();trace.collect();runs=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()];frames=[]
        for frame in sorted({r['frame'] for r in rows if r.get('phase')==3}):
            stages=[r for r in rows if r.get('frame')==frame and ((r['event']=='connected_post' and r['pass'] in RASTER.values()) or
                (r['event']=='connected_compute' and r['kernel'] in COMPUTE.values()))]
            end=next((r['report'] for r in rows if r.get('frame')==frame and r['event']=='depth_stream_end'),{})
            order=[r.get('pass',r.get('kernel')) for r in stages]
            frames.append(dict(frame=frame,stages=stages,streamReport=end,
                complete=len(stages)==5 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages),
                expectedOrder=order==['normal_downsample','ssr_raytrace','ssr_blur_h','ssr_blur_v','fog_reflections']))
        runs.append(dict(path=str(path),frames=frames))
    write(BASE/'reflection-chain-report.json',dict(runs=runs,performanceMeasured=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','sources','compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
