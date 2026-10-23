"""V172: extend the connected compact stream through fog and water composition.

Connect MAIN/SSS/deferred to native copy, fog/reflections and water composition.
SSR and water inputs remain explicitly native. Offscreen correctness, not timing.
"""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_connected_post as previous
import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v172-final-composition'
PRIOR=previous.BASE
TARGETS=[68,69,70,71,72,73,1]
POST={'61004d645ac1634bead7e0c049d8e4c3bffef0ff83725237e624cfa23932c867':'fog_reflections','f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6':'water_blend'}
COPY='dc0fd6b7c9b85ee86edae933d8cfbd354b8cb2377311c53017003da9efee2ed8'
POST.update({
    '61b05505ceb5c0aa70c4eeaca233d5513774c55e8a13a2a2c4a3bf26af5cfc24':'volumetric_composite',
    'db4e9b470edc46da0c52507490b21e4dbbfeb4c7d0b369023655ea144dd616e4':'refraction',
    '37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d':'tonemap',
    'eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a':'fullscreen_vr'})
read=settled.read


def sources():
    BASE.mkdir(parents=True,exist_ok=True)
    bank=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')
    overlay=BASE/'overlay'
    for item in read(PRIOR/'overlay-manifest.json')['overlayFiles']:
        source=PRIOR/'overlay'/item['path'];assert sha(source)==item['sha256']
        destination=overlay/item['path'];destination.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(source,destination)
    native=Path(bank['nativeSource'])
    for name in ('ISCompositeLensFlareVolumetricLighting.hlsl','ISRefraction.hlsl','ISHDR.hlsl','ISFullScreenVR.hlsl'):
        path=overlay/name; source=(native/name).read_text()
        if name=='ISRefraction.hlsl':
            source=source.replace('    // 1.0 = current CS behavior;',"""#if AFW_COMPACT_DOMAIN
    // Preserve the native packed-domain refraction scale and edge attenuation.
    texCoordOriginal.x = (texCoordOriginal.x + AFW_COMPACT_EYE) * 0.5;
#endif
    // 1.0 = current CS behavior;""")
            source=source.replace('    return FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(\n        lerp(texCoord, texCoordClamped, normalOriginal.z));',"""    float2 result = lerp(texCoord, texCoordClamped, normalOriginal.z);
#if AFW_COMPACT_DOMAIN
    result *= FrameBuffer::DynamicResolutionParams1.xy;
    result = clamp(result, float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * AFW_COMPACT_EYE, 0),
        float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * (AFW_COMPACT_EYE + 1), FrameBuffer::DynamicResolutionParams1.y));
    result.x = result.x * 2.0 - AFW_COMPACT_EYE;
    return result;
#else
    return FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(result);
#endif""")
        if name=='ISHDR.hlsl':
            source=source.replace('float3 bloomColor = 0;',"""float2 nativeUV = uv, nativeTexCoord = input.TexCoord;
#if AFW_COMPACT_DOMAIN
    // Bloom and exposure remain native branch inputs in this experiment.
    nativeTexCoord.x = (nativeTexCoord.x + AFW_COMPACT_EYE) * 0.5;
    nativeUV = FrameBuffer::DynamicResolutionParams1.xy * nativeTexCoord;
    nativeUV = clamp(nativeUV, float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * AFW_COMPACT_EYE, 0),
        float2(0.5 * FrameBuffer::DynamicResolutionParams2.z * (AFW_COMPACT_EYE + 1), FrameBuffer::DynamicResolutionParams1.y));
#endif
    float3 bloomColor = 0;""")
            source=source.replace('ImageTex.Sample(ImageSampler, uv)','ImageTex.Sample(ImageSampler, nativeUV)')
            source=source.replace('ImageTex.Sample(ImageSampler, input.TexCoord.xy)','ImageTex.Sample(ImageSampler, nativeTexCoord)')
            source=source.replace('AvgTex.Sample(AvgSampler, input.TexCoord.xy)','AvgTex.Sample(AvgSampler, nativeTexCoord)')
        if name=='ISFullScreenVR.hlsl':
            source=source.replace('float3 noise = ScreenSpaceDither(input.Position.xy);',"""float2 noisePosition = input.Position.xy;
#if AFW_COMPACT_DOMAIN && AFW_COMPACT_EYE == 1
    uint width, height; ImageTex.GetDimensions(width, height);
    // The right-eye diagnostic raster has one padding column; retain native
    // screen-space noise phase without borrowing any native color pixels.
    noisePosition.x += width - 1;
#endif
    float3 noise = ScreenSpaceDither(noisePosition);""")
        path.write_text(source)
    census.write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(overlay).as_posix(),sha256=sha(p)) for p in sorted(overlay.rglob('*')) if p.is_file()]))
    wanted=set(POST)-set(previous.POST)
    catalog=read(BASE.parent/'v133-native-replay/20261002-193813-594996/camera-job.json')
    selected={r['nativeSHA256']:r for r in catalog['requests'] if r['nativeSHA256'] in wanted}
    extra=read(BASE.parent/'v167-connected-raster-phase/camera-job.json')
    selected.update({r['nativeSHA256']:r for r in extra['requests'] if r['nativeSHA256'] in wanted})
    code='61b05505ceb5c0aa70c4eeaca233d5513774c55e8a13a2a2c4a3bf26af5cfc24'
    if code not in selected:
        request=json.loads(json.dumps(selected['db4e9b470edc46da0c52507490b21e4dbbfeb4c7d0b369023655ea144dd616e4']))
        request.update(ordinal=3719,nativeSHA256=code)
        request['recipe']['path']='ISCompositeLensFlareVolumetricLighting.hlsl'
        request['recipe']['macros'].insert(2,dict(name='VOLUMETRIC_LIGHTING',value=None))
        request['nativeBytecodeFile']=str(Path(request['nativeBytecodeFile']).with_name(code+'.dxbc'))
        selected[code]=request
    assert len(selected)==4
    job=dict(catalog,requests=list(selected.values()),bytecodeOutput=str(BASE/'camera-bytecode'))
    census.write(BASE/'camera-job.json',job)
    return bank,job


def compile():
    bank,_=sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),bank['nativeSource'],
        str(BASE/'overlay'),str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)
    census.write(BASE/'compiled-sources.json',dict(jobSHA256=sha(BASE/'camera-job.json'),overlaySHA256=sha(BASE/'overlay-manifest.json'),resultsSHA256=sha(BASE/'camera-results.jsonl')))
    prepare()


def prepare():
    bank,camera=sources();receipt=read(PRIOR/'verification.json')
    assert read(BASE/'compiled-sources.json')==dict(jobSHA256=sha(BASE/'camera-job.json'),overlaySHA256=sha(BASE/'overlay-manifest.json'),resultsSHA256=sha(BASE/'camera-results.jsonl'))
    for name in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json'):
        source=PRIOR/name
        assert sha(source)==next(x['sha256'] for x in receipt['assets'] if Path(x['path'])==source)
        if name!='scene-job.json':shutil.copyfile(source,BASE/name)
    requests={r['ordinal']:r for r in camera['requests']}
    rows=[json.loads(line) for line in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(requests) and {r['ordinal'] for r in rows}==set(requests)
    candidates={}
    for row in rows:
        request=requests[row['ordinal']];code=request['nativeSHA256']
        assert 'error' not in row and row['native']['matched'] and row['native']['reproducedSHA256']==code
        assert row['recipe']==request['recipe']
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in row['variants'])
        candidates[code]=row['variants']
    job=read(PRIOR/'scene-job.json')
    for p in job['programs']:
        code=p['original']['sha256']
        if code in candidates:
            p['cameras']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in candidates[code]]
        if code in POST: p['connectedRaster']=POST[code]
    present={p['original']['sha256'] for p in job['programs']}
    for request in camera['requests']:
        code=request['nativeSHA256']
        if code in present:continue
        recipe=hashlib.sha256(json.dumps(request['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest()
        job['programs'].append(dict(original=dict(path=request['nativeBytecodeFile'],sha256=code),
            cameras=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in candidates[code]],
            stage=1,recipe=recipe,probeRasterPhase=True,connectedRaster=POST[code]))
    assert len(job['programs'])==103
    tree={}
    for folder in (Path(bank['nativeSource']),BASE/'overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    blob=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();blob+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(blob).hexdigest()
    job['candidateDefinition']='connected MAIN through final VR color; native SSR, water, geometry motion, volumetric light, refraction mask and bloom/exposure branch inputs remain explicit'
    census.write(BASE/'scene-job.json',job)
    return job


def tests():
    prepare();binary=INPUT/'build/vs/Release'
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    for device in ('hardware','warp'):
        for exe,args in (
            ('OCUAFWCompactResourceMapTests.exe',[device,BASE/f'resource-map-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe',[device,BASE/'scene-job.json',BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-r32-{device}.json','r32']),
            ('OCUAFWCompactDepthChainTests.exe',[device,BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe',[device,BASE/f'compute-chain-{device}.json',native,BASE/'overlay',BASE.parent/'v167-connected-raster-phase/overlay']),
        ):subprocess.run([str(binary/exe),*map(str,args)],check=True)
        shutil.copyfile(PRIOR/f'passive-{device}.json',BASE/f'passive-{device}.json')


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
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==census.ORIGINAL_CS
    installed=installed_sources()
    changed={'AFWCompactResourceMap.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactPostChainTests.cpp','AFWCompactResourceMapTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','depth-chain','compute-chain','post-chain','resource-map','passive'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='depth-chain':
                assert r['nativeCoordinateScopeTested'] and r['nativePlacementNegativeCases']>=4
                assert r['nativeCoordinateExperiment'][0]['depth']['changedPixels']==0
                assert all(x['connected']['changedPixels']==0 and x['color']['maxByteDifference']<=1 for x in r['nativeCoordinateExperiment'])
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=9
                assert all(x['exact'] and x['nativeSeedImages']==1 for x in r['temporalMaskFrames'])
                assert all(e['maxError']<.005 and e['meanError']<1e-6 for e in r['activeBurley']['eyes'])
            if prefix=='resource-map':assert r['retirementTested']
            if prefix=='post-chain':assert r['finalCompositionTested'] and r['finalSourcePoisonRejected'] and r['distinctBloomRegions'] and r['scratchPressureTested'] and r['connectedPostChainTested'] and r['nativeScenePoisonRejected'] and r['distinctSSRRegions'] and r['negativeCases']>=4
            if prefix=='passive':assert sha(p)==sha(PRIOR/p.name)
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactPostContracts.h',INPUT/'tests/AFWCompactResourceMapTests.cpp',INPUT/'src/AFWCompactFullscreenPass.h',INPUT/'src/AFWCompactCopyCompute.h',INPUT/'tests/AFWCompactPostChainTests.cpp',INPUT/'CMakeLists.txt'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json','compiled-sources.json')]
    assets += [Path(c['path']) for p in job['programs'] if p['original']['sha256'] in POST for c in p['cameras']]
    assets += [Path(p['original']['path']) for p in job['programs'] if p.get('connectedCompute')=='copy_region']
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(installed),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))


def configure():
    color.TARGETS=TARGETS
    mixed.BASE=BASE;census.VERSION=172;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        nativeRasterCoordinates=True,connectedColorTargets=TARGETS,connectedColorFrameLimit=2,
        connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V172 connected-post test armed; no game launch.')


def collect():
    color.BASE=BASE;color.configure=configure;color.collect()
    reports=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        reports.append(dict(path=str(p),**previous.previous.previous.summarize([json.loads(line) for line in p.open()])))
    census.write(BASE/'compute-chain-report.json',dict(runs=reports,wholePipelineReady=False,performanceMeasured=False))
    post=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(line) for line in p.open()]
        frames=[]
        for end in (r for r in rows if r['event']=='depth_stream_end' and r['report'].get('computeEvents')):
            frame=end['frame']
            records=[r for r in rows if r['event']=='connected_post' and r['frame']==frame]
            complete=all(len(found:=[r for r in records if r['pass']==name])==1 and found[0].get('success') and
                {(x['output'],x['eye']) for x in found[0].get('results',[]) if x.get('available')}=={(0,0),(0,1)} for name in POST.values())
            copies=[r for r in rows if r['event']=='connected_compute' and r['frame']==frame and r['kernel']=='copy_region']
            frames.append(dict(frame=frame,bothPostComparisonsAvailable=complete,copyEvents=copies,postEvents=records,
                failures=end['report']['failures'],firstFailure=end['report'].get('firstFailure')))
        post.append(dict(path=str(p),frames=frames))
    census.write(BASE/'post-chain-report.json',dict(runs=post,wholePipelineReady=False,performanceMeasured=False))


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
