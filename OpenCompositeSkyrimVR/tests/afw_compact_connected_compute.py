"""V168: connected compact G-buffer -> Burley SSS -> copy -> deferred lighting.

Full resolution, offscreen native comparisons. Main color before SSS and
geometry motion vectors still have explicitly recorded native seeds.
"""
import argparse
from datetime import datetime
import hashlib
import struct
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v168-connected-compute'
PRIOR=BASE.parent/'v167-connected-raster-phase'
read=settled.read
KERNELS={
    'e2b60e58b8b88ee4a0e4659fc8d4769b771e23f318da305972805a04812261d5':'burley_sss',
    'd7653261e18ac7163c17fae0f4d9e0b2ea3fe252d19ab9e4756ce945a5c8fb26':'deferred_composite',
}


def sources():
    BASE.mkdir(parents=True,exist_ok=True)
    bank=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')
    overlay=BASE/'overlay'
    manifest=read(PRIOR/'overlay-manifest.json')
    for item in manifest['overlayFiles']:
        source=PRIOR/'overlay'/item['path'];assert sha(source)==item['sha256']
        destination=overlay/item['path'];destination.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(source,destination)
    burley=(Path(bank['nativeSource'])/'SubsurfaceScattering/Burley.hlsli').read_text()
    signature='float4 BurleyNormalizedSS(uint2 DTid, float2 texCoord, uint eyeIndex, float sssAmount, bool humanProfile, bool isFemale)\n{'
    assert burley.count(signature)==1
    burley=burley.replace(signature,signature+'''
#if AFW_COMPACT_DOMAIN
    // Preserve the native diffusion radius, random sequence and sample rounding
    // in virtual packed coordinates. Storage and dispatched work remain W x H.
    float4 diffusionDim = SharedData::BufferDim;
    diffusionDim.x *= 2.0;
    diffusionDim.z *= 0.5;
    uint2 diffusionPixel = DTid + uint2(eyeIndex * uint(SharedData::BufferDim.x), 0);
    texCoord = (float2(diffusionPixel) + 0.5) * diffusionDim.zw;
#define AFW_BURLEY_DIM diffusionDim
#else
#define AFW_BURLEY_DIM SharedData::BufferDim
#endif
''')
    burley=burley.replace('SharedData::BufferDim.z / uvScale.x + SharedData::BufferDim.w / uvScale.y',
                           'AFW_BURLEY_DIM.z / uvScale.x + AFW_BURLEY_DIM.w / uvScale.y')
    burley=burley.replace('int3 seed = int3(DTid.xy, 0);','''int3 seed = int3(DTid.xy, 0);
#if AFW_COMPACT_DOMAIN
    seed.xy = diffusionPixel;
#endif''')
    burley=burley.replace('float2 clampedUV = saturate(Stereo::ClampToEyeUV(sampleUV, eyeIndex));','''float2 clampedUV;
#if AFW_COMPACT_DOMAIN
        clampedUV = clamp(sampleUV, float2(eyeIndex * 0.5, 0), float2((eyeIndex + 1) * 0.5, 1));
#else
        clampedUV = saturate(Stereo::ClampToEyeUV(sampleUV, eyeIndex));
#endif''')
    burley=burley.replace('clampedUV * SharedData::BufferDim.xy','clampedUV * AFW_BURLEY_DIM.xy')
    burley=burley.replace('uint2 afwSize = uint2(SharedData::BufferDim.xy);','uint2 afwSize = uint2(AFW_BURLEY_DIM.xy);')
    burley=burley.replace('\t\tfloat maskSample = MaskTexture[samplePixcoord].x;','''#if AFW_COMPACT_DOMAIN
        samplePixcoord.x -= eyeIndex * uint(SharedData::BufferDim.x);
#endif
        float maskSample = MaskTexture[samplePixcoord].x;''')
    (overlay/'SubsurfaceScattering/Burley.hlsli').write_text(burley)
    census.write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(overlay).as_posix(),sha256=sha(p)) for p in sorted(overlay.rglob('*')) if p.is_file()]))
    job=read(PRIOR/'camera-job.json')
    programs=[p for p in bank['programs'] if p['nativeSHA256'] in KERNELS]
    assert len(programs)==2
    job['requests']=[dict(ordinal=i,recipe=p['recipe'],nativeSHA256=p['nativeSHA256'],
                         nativeBytecodeFile=p['nativeBytecodeFile'],origin='disk_cache') for i,p in enumerate(programs)]
    job['bytecodeOutput']=str(BASE/'camera-bytecode')
    census.write(BASE/'camera-job.json',job)
    return bank,job


def compile():
    bank,_=sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),bank['nativeSource'],
        str(BASE/'overlay'),str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),
        str(BASE/'camera-results.jsonl')],check=True)
    census.write(BASE/'compiled-sources.json',dict(jobSHA256=sha(BASE/'camera-job.json'),
        overlaySHA256=sha(BASE/'overlay-manifest.json'),resultsSHA256=sha(BASE/'camera-results.jsonl')))
    prepare()


def prepare():
    _,camera=sources();prior=read(PRIOR/'verification.json')
    compiled=read(BASE/'compiled-sources.json')
    assert compiled==dict(jobSHA256=sha(BASE/'camera-job.json'),overlaySHA256=sha(BASE/'overlay-manifest.json'),resultsSHA256=sha(BASE/'camera-results.jsonl'))
    for name in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json'):
        source=PRIOR/name
        assert sha(source)==next(x['sha256'] for x in prior['assets'] if Path(x['path'])==source)
        if name!='scene-job.json':shutil.copyfile(source,BASE/name)
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in camera['requests']}
    rows=[json.loads(line) for line in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(requests)==2
    for row in rows:
        req=requests[row['ordinal']];code=req['nativeSHA256']
        assert 'error' not in row and row['native']['matched'] and row['native']['reproducedSHA256']==code
        assert row['recipe']==req['recipe']
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in row['variants'])
        job['programs'].append(dict(original=dict(path=req['nativeBytecodeFile'],sha256=code),
            cameras=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in row['variants']],stage=2,
            recipe=hashlib.sha256(json.dumps(req['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest(),
            connectedCompute=KERNELS[code]))
    assert len(job['programs'])==99
    tree={}
    for folder in (Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']),BASE/'overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    blob=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();blob+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(blob).hexdigest()
    job['candidateDefinition']='connected raster G-buffers and depth into SSS, copy-back and deferred; explicit native main/motion seeds'
    census.write(BASE/'scene-job.json',job)
    return job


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
    changed={'AFWCompactSceneInputs.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h','CMakeLists.txt'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for program in job['programs']:
        for code in [program['original'],*program['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','passive','depth-chain','compute-chain'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['connectedRasterPhaseTested'] and r['persistentPhaseStorageTested']
            if prefix=='depth-chain':assert r['phaseConnected']['changedPixels']==0 and r['persistentPhaseConnected']['changedPixels']==0
            if prefix=='passive':assert r['pixelsUnchanged']==663 and r['menuCycleTriggerTested']
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=6
                assert r['activeBurley']['exercisedPixels']>5000 and all(e['maxError']<.005 and e['meanError']<1e-6 and e['fixedChangedPixels']<=5 and e['oldChangedPixels']>1000 for e in r['activeBurley']['eyes'])
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'CMakeLists.txt',
        INPUT/'src/AFWCompactConnectedCompute.h',INPUT/'tests/AFWCompactComputeChainTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);source_files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);source_files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json','compiled-sources.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    assets += [Path(c['path']) for p in job['programs'] if p.get('connectedCompute') for c in p['cameras']]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=source_files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(installed),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))


def configure():
    mixed.BASE=BASE;census.VERSION=168;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        connectedColorTargets=color.TARGETS,connectedCompute=list(KERNELS.values()),connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V168 connected compute armed; no game launch.')


def collect():
    color.BASE=BASE;color.configure=configure;color.collect()
    records=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        records += [r for line in p.open() if (r:=json.loads(line))['event']=='connected_compute']
    census.write(BASE/'compute-chain-report.json',dict(records=records,
        bothKernelsCompared=set(r['kernel'] for r in records)==set(KERNELS.values()),
        wholePipelineReady=False,performanceMeasured=False))


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('compile','prepare','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
