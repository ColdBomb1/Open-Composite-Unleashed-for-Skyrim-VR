"""V185: connect both native bloom filters and compact tonemapping."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_hdr_chain as previous
from prepare_afw_native_bloom import ROLES, relocate
import afw_compact_volumetric_chain as chain
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v185-bloom-chain'
PRIOR=previous.BASE
SHADOW=chain.SHADOW
NATIVE=chain.NATIVE
CATALOG=chain.CATALOG
trace=previous.trace
read=previous.read
write=previous.write
TONE='37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d'


def analyze():
    BASE.mkdir(exist_ok=True)
    report=read(PRIOR/'hdr-chain-report.json')
    assert len(report['runs'])==1
    frames=report['runs'][0]['frames']
    assert len(frames)==2 and all(f['complete'] and f['expectedOrder'] and not f['streamReport']['failures'] for f in frames)
    path=next((PRIOR/'runtime').glob('*/execution.jsonl'));rows=[json.loads(l) for l in path.open()]
    states={r['id']:r for r in rows if r['event']=='state'}
    summary=next(r for r in rows if r['event']=='summary');assert summary['reason']=='complete' and not summary['failed']
    stages=[]
    for r in rows:
        if r['event']!='command' or r['frame'] not in [f['frame'] for f in frames]:continue
        state=states[r['state']];h=(state.get('ps') or {}).get('sha256')
        if h not in ROLES:continue
        cb=next(x for x in r['constantSamples'] if x['slot']==2 and x['stage']=='ps')
        data=(path.parent/'cpu-constants'/(cb['cpuContents']['sha256']+'.bin')).read_bytes()
        assert len(data)==304 and cb['firstConstant']==0
        stages.append(dict(role=ROLES[h],command=r,state=state,parameters=[struct.unpack_from('<4f',data,i) for i in range(0,304,16)]))
    assert len(stages)==4
    readers=[]
    for f in frames:
        slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['frame']==f['frame'])
        ids={s['resource']:s['target'] for s in slots if s['kind']==0 and s['target'] in (22,24)}
        for r in rows:
            if r['event']!='command' or r['frame']!=f['frame']:continue
            for stage in ('vs','ps','cs'):
                shader=states[r['state']].get(stage) or {}
                for binding in shader.get('bindings',[]):
                    resource=(binding.get('view') or {}).get('resource')
                    if resource in ids:
                        h=shader.get('sha256');target=ids[resource]
                        assert (target==22 and ROLES.get(h)=='bloom_horizontal') or (target==24 and h==TONE)
                        readers.append(dict(frame=f['frame'],ordinal=r['ordinal'],shader=h,target=target,stage=stage,slot=binding['slot']))
    assert len(readers)==4
    write(PRIOR/'interpretation.json',dict(summary=summary,worldFrames=frames,performanceMeasured=False,
        conclusions=['All six HDR stages and compact exposure consumption completed in both world frames.',
        'No stream or allocation failure. Numeric differences remain, especially coarse luminance levels; whole-image equality is not claimed.']))
    write(BASE/'native-bloom-contract.json',dict(capture=str(path),captureSHA256=sha(path),stages=stages,allBloomReaders=readers,
        performanceMeasured=False,remainingDependencies=['previous four-pixel exposure','native SSR branch','shared/external rendering inputs']))


def sources():
    BASE.mkdir(exist_ok=True);shutil.copytree(PRIOR/'overlay',BASE/'overlay',dirs_exist_ok=True)
    p=BASE/'overlay/ISHDR.hlsl';s=p.read_text()
    needle='    float3 bloomColor = 0;'
    assert s.count(needle)==1
    s=s.replace(needle,"""    float2 bloomUV = nativeUV, bloomTexCoord = nativeTexCoord;
#if AFW_COMPACT_DOMAIN
    uint bloomWidth, bloomHeight;
    ImageTex.GetDimensions(bloomWidth, bloomHeight);
    uint sceneWidth, sceneHeight;
    BlendTex.GetDimensions(sceneWidth, sceneHeight);
    float nativeBloomWidth = floor(sceneWidth * 2.0 / 4.0);
    float bloomOrigin = AFW_COMPACT_EYE * floor(nativeBloomWidth * 0.5);
    bloomUV.x = (bloomUV.x * nativeBloomWidth - bloomOrigin) / bloomWidth;
    bloomTexCoord.x = (bloomTexCoord.x * nativeBloomWidth - bloomOrigin) / bloomWidth;
#endif
    float3 bloomColor = 0;""")
    s=s.replace('ImageTex.Sample(ImageSampler, nativeUV)','ImageTex.Sample(ImageSampler, bloomUV)')
    s=s.replace('ImageTex.Sample(ImageSampler, nativeTexCoord)','ImageTex.Sample(ImageSampler, bloomTexCoord)')
    s=s.replace('// Bloom and exposure remain native branch inputs in this experiment.', '// Preserve native sampling positions before mapping the compact bloom image.')
    p.write_text(s)
    write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job=read(SHADOW/'camera-job.json');catalog=read(CATALOG/'all-replay-job.json')
    r=next(r for r in catalog['requests'] if r['nativeSHA256']==TONE)
    r['nativeBytecodeFile']=str(CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{TONE}.dxbc')
    job['requests']=[r];job['bytecodeOutput']=str(BASE/'camera-bytecode');write(BASE/'camera-job.json',job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'overlay'),
        str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)
    proof=[]
    for h,role in ROLES.items():
        path=next((BASE.parent/'v136-native-execution/runtime').glob('*/unknown-dxbc/'+h+'.dxbc'))
        code,record=relocate(path.read_bytes());dst=BASE/'camera-bytecode'/f'{role}.dxbc';dst.write_bytes(code)
        record.update(originalPath=str(path),path=str(dst),sha256=sha(dst));proof.append(record)
    write(BASE/'native-bloom-proof.json',proof)


def prepare():
    job=read(PRIOR/'scene-job.json')
    rows=[json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()];assert len(rows)==1
    r=rows[0];assert r['native']['matched'] and r['native']['reproducedSHA256']==TONE and 'error' not in r
    assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
    tone=next(p for p in job['programs'] if p['original']['sha256']==TONE)
    tone['cameras']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']]
    tone['recipe']=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest()
    for p in read(BASE/'native-bloom-proof.json'):
        code,proof=relocate(Path(p['originalPath']).read_bytes());assert hashlib.sha256(code).hexdigest()==p['sha256']
        asset=dict(path=p['path'],sha256=p['sha256'])
        job['programs'].append(dict(original=dict(path=p['originalPath'],sha256=p['originalSHA256']),cameras=[asset,asset],
            stage=1,recipe=p['sha256'],probeRasterPhase=True,connectedRaster=ROLES[p['originalSHA256']]))
    tree={}
    for root in (NATIVE,BASE/'overlay'):
        for p in root.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(root).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        b=name.encode();payload+=struct.pack('<I',len(b))+b+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='Six compact HDR stages followed by both native bloom filters and compact bloom consumption in tonemapping'
    job['connectedBloomFilters']=True
    job['rules'] += [dict(kind=0,target=t,format=26) for t in (22,24)]
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=previous.previous.TARGETS;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=185;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    binaries={'OCUAFWCompactHDRTests.exe','OpenCompositeInput.dll','OCUAFWCompactManifestTests.exe','OCUAFWCompactVolumetricTests.exe','OCUAFWCompactPostChainTests.exe',
              'OCUAFWCompactSceneTrialTests.exe','OCUAFWCompactDepthChainTests.exe','OCUAFWCompactComputeChainTests.exe'}
    identities={name:sha(INPUT/'build/vs/Release'/name) for name in binaries}
    for device in ('hardware','warp'):
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactHDRTests.exe'),device,str(PRIOR/'scene-job.json'),str(BASE/f'hdr-chain-{device}.json')],check=True)
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactHDRTests.exe'),device,str(BASE/'scene-job.json'),str(BASE/f'bloom-chain-{device}.json')],check=True)
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactManifestTests.exe'),device,
            str(BASE/'scene-job.json'),str(SHADOW/'scene-job.json'),str(BASE/f'manifest-{device}.json')],check=True)
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactVolumetricTests.exe'),device,
            str(BASE/'scene-job.json'),str(BASE/f'volumetric-{device}.json')],check=True)
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactPostChainTests.exe'),device,
            str(PRIOR/'scene-job.json'),str(BASE/f'post-chain-{device}.json')],check=True)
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
             'AFWCompactSceneInputs.h','AFWCompactHDR.h','AFWCompactHDRTests.cpp','AFWCompactPostChainTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json')
    assert all(p==q for p,q in zip(job['programs'],old['programs']) if p['original']['sha256']!=TONE) and len(job['programs'])==118
    assert (job['width'],job['height'])==(7294,3647) and job['connectedHDRReduction'] and job['connectedVolumetricHistory']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('manifest','hdr-chain','bloom-chain','volumetric','post-chain','scene','scene-r32','depth-chain','compute-chain'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            if prefix=='manifest':
                assert r['programs']==118 and r['createdShaders']==354 and r['productionTrialInitialized'] and r['productionCaptureInitialized']
                assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['controlRejection']=='trial_raster_phase_bank'
            if prefix in ('hdr-chain','bloom-chain'):assert r['nativeIntermediatePoisoned'] and r['tonemapUsesOwnedExposure'] and r['independentNativeOracle'] and len(r['cases'])==4 and r['negativeCases']>=48
            if prefix=='bloom-chain':assert r['connectedBloomTested'] and r['tonemapUsesOwnedBloom'] and r['ownedBloomPositiveControl']
            if prefix=='volumetric':assert r['ownedHistoryTested'] and r['nativeHistoryPoisoned'] and len(r['historyCases'])==8
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='compute-chain':assert r['connectedMotionTested'] and r['nativeMotionPoisoned']
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactBloom.h',INPUT/'tests/AFWCompactHDRTests.cpp',Path(__file__).with_name('prepare_afw_native_bloom.py')}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','known-programs.json','capture.request','camera-job.json','camera-results.jsonl',
        'overlay-manifest.json','native-bloom-contract.json','native-bloom-proof.json','tested-binaries.json')]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]+list((BASE/'camera-bytecode').glob('*.dxbc'))
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V185 verified: eighteen GPU checks, HDR plus both bloom filters, poisoned native intermediate controls.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=previous.previous.TARGETS,connectedColorFrameLimit=2,connectedVolumetric=True,connectedHDRReduction=True,connectedBloomFilters=True,
        traceColorDraws=False,traceColorFullResolution=False,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V185 armed; no game launch.')


def collect():
    configure();trace.collect()
    runs=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(l) for l in path.open()];frames=[]
        for frame in sorted({r['frame'] for r in rows if r.get('phase')==3}):
            stages=[r for r in rows if r.get('frame')==frame and r['event']=='connected_post' and r['pass'].startswith('bloom_')]
            tone=[r for r in rows if r.get('frame')==frame and r['event']=='connected_post' and r['pass']=='tonemap']
            end=next((r['report'] for r in rows if r.get('frame')==frame and r['event']=='depth_stream_end'),{})
            frames.append(dict(frame=frame,stages=stages,tonemap=tone,streamReport=end,
                complete=len(stages)==2 and all(r.get('success') and len(r.get('results',[]))==2 for r in stages),
                expectedOrder=[r['pass'] for r in stages]==['bloom_vertical','bloom_horizontal']))
        runs.append(dict(path=str(path),frames=frames))
    write(BASE/'bloom-chain-report.json',dict(runs=runs,perDrawColorTraceIntentionallyDisabled=True,performanceMeasured=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('analyze','sources','compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
