"""V253: native Burley coordinate arithmetic with compact storage/work."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

import afw_native_execution as capture
import afw_world_pipeline as world
import afw_burley_coordinates as source_patch
from afw_compact_mixed_depth import MARKER
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v253-burley-coordinates'
PRIOR=BASE.parent/'v252-shadow-writers'
LIGHTING=BASE.parent/'v251-deferred-coordinates'
read=lambda p:json.loads(p.read_text())
write=world.write
NATIVE=Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
PROGRAM='e2b60e58b8b88ee4a0e4659fc8d4769b771e23f318da305972805a04812261d5'
CHANGED={'AFWCompactSharedDimensions.h','AFWCompactSceneInputs.h','AFWCompactConnectedCompute.h',
    'AFWCompactSceneTrial.h','AFWCompactComputeChainTests.cpp','AFWCompactManifestTests.cpp','AFWCompactPipelineTests.cpp'}


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=253;capture.verify=verify


def compile():
    BASE.mkdir(exist_ok=True)
    shutil.copytree(LIGHTING/'lighting-overlay',BASE/'lighting-overlay',dirs_exist_ok=True)
    for name,patch in [('SubsurfaceScattering/Burley.hlsli',source_patch.patch),
                       ('SubsurfaceScattering/SeparableSSSCS.hlsl',source_patch.patch_entry)]:
        p=BASE/'lighting-overlay'/name;p.write_text(patch(p.read_text()))
    write(BASE/'lighting-overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'lighting-overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'lighting-overlay').rglob('*')) if p.is_file()]))
    job=read(BASE.parent/'v168-connected-compute/camera-job.json')
    job['requests']=[r for r in job['requests'] if r['nativeSHA256']==PROGRAM];assert len(job['requests'])==1
    job['bytecodeOutput']=str(BASE/'lighting-bytecode');write(BASE/'lighting-compiler-job.json',job)
    with (BASE/'compiler.txt').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'lighting-overlay'),
            str(BASE/'lighting-compiler-job.json'),str(BASE/'lighting-overlay-manifest.json'),str(BASE/'lighting-compiler-results.jsonl')],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'lighting-compilation.json',{name:sha(BASE/name) for name in
        ('lighting-compiler-job.json','lighting-overlay-manifest.json','lighting-compiler-results.jsonl')})


def prepare():
    for name,digest in read(BASE/'lighting-compilation.json').items():assert sha(BASE/name)==digest
    rows=[json.loads(x) for x in (BASE/'lighting-compiler-results.jsonl').read_text().splitlines()]
    assert len(rows)==1;row=rows[0]
    assert row['native']['matched'] and row['native']['reproducedSHA256']==PROGRAM
    assert len(row['variants'])==2 and {v['eye'] for v in row['variants']}=={0,1}
    assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in row['variants'])
    job=read(PRIOR/'scene-job.json')
    replacement=dict(next(p for p in job['programs'] if p['original']['sha256']==PROGRAM))
    replacement['cameras']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in sorted(row['variants'],key=lambda v:v['eye'])]
    job['burleyCoordinateProgram']=replacement
    tree={}
    for folder in (NATIVE,BASE/'lighting-overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();payload+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['burleyCoordinateSourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='V253 WORLD: Burley retains original numeric dimensions and fused sample coordinates while storage and dispatch remain single-eye; prior deferred and full matched-stage controls retained'
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def run(exe,device,args,label,commands):
    with (BASE/f'{label}-{device}.txt').open('w') as log:
        subprocess.run([str(INPUT/'build/vs/Release'/exe),device,*map(str,args)],check=True,stdout=log,stderr=subprocess.STDOUT)
    commands.append(dict(binary=exe,device=device,label=label,args=list(map(str,args))))


def tests():
    prepare()
    names=set(read(LIGHTING/'tested-binaries.json'))|{'OCUAFWCompactPipelineTests.exe'}
    with (BASE/'test-build.txt').open('w') as log:
        subprocess.run(['cmake','--build',str(INPUT/'build/vs'),'--config','Release','--target',
            *sorted(Path(n).stem for n in names),'--parallel','4'],check=True,stdout=log,stderr=subprocess.STDOUT)
    ids={n:sha(INPUT/'build/vs/Release'/n) for n in names};commands=[]
    import afw_compact_reflection_chain as reflection
    terrain=BASE.parent/'v202-specular-audit'
    for device in ('hardware','warp'):
        jobs=[
            ('OCUAFWCompactPipelineTests.exe',[BASE.parent/'v145-pipeline-domain/pipeline-job.json',BASE/f'numeric-pipeline-{device}.json'],'numeric-pipeline'),
            ('OCUAFWCompactComputeChainTests.exe',[BASE/f'coordinates-{device}.json',NATIVE,LIGHTING/'overlay',BASE.parent/'v167-connected-raster-phase/overlay',LIGHTING/'lighting-overlay',BASE/'lighting-overlay'],'coordinates'),
            ('OCUAFWCompactManifestTests.exe',[BASE/'scene-job.json',reflection.SHADOW/'scene-job.json',BASE/f'manifest-{device}.json'],'manifest'),
            ('OCUAFWCompactReflectionTests.exe',[BASE/'scene-job.json',BASE/f'reflections-{device}.json'],'reflections'),
            ('OCUAFWCompactHDRTests.exe',[BASE/'scene-job.json',BASE/f'bloom-chain-{device}.json'],'bloom-chain'),
            ('OCUAFWCompactVolumetricTests.exe',[BASE/'scene-job.json',BASE/f'volumetric-{device}.json'],'volumetric'),
            ('OCUAFWCompactPostChainTests.exe',[BASE.parent/'v184-hdr-chain/scene-job.json',BASE/f'post-chain-{device}.json'],'post-chain'),
            ('OCUAFWCompactSceneTrialTests.exe',[BASE/f'scene-{device}.json'],'scene'),
            ('OCUAFWCompactSceneTrialTests.exe',[BASE/f'scene-r32-{device}.json','r32'],'scene-r32'),
            ('OCUAFWCompactDepthChainTests.exe',[BASE/f'depth-chain-{device}.json'],'depth-chain'),
            ('OCUAFWCompactWaterInputTests.exe',[BASE/f'water-inputs-{device}.json'],'water-inputs'),
            ('OCUAFWCompactWaterSamplingTests.exe',[INPUT/'shaders',BASE/f'water-sampling-{device}.json'],'water-sampling'),
            ('OCUAFWCompactInactiveInputTests.exe',[BASE/'scene-job.json',BASE/f'inactive-inputs-{device}.json'],'inactive-inputs'),
            ('OCUAFWCompactColorTraceTests.exe',[BASE/f'full-color-trace-{device}.json','dense'],'full-color-trace'),
            ('OCUAFWCommandConstantTests.exe',[BASE/f'constants-{device}-scratch',BASE/f'constants-{device}.json'],'constants'),
            ('OCUAFWNativeExecutionTests.exe',[BASE/f'execution-{device}-scratch',BASE/f'execution-{device}.json'],'execution'),
            ('OCUAFWObservedSceneConstantsTests.exe',[NATIVE,LIGHTING/'overlay',terrain/'shader-review/terrain-vertices.json',BASE/f'terrain-vertices-{device}.json'],'terrain-vertices'),
            ('OCUAFWCompactVertexCaptureTests.exe',[BASE/f'vertex-transport-{device}.json'],'vertex-transport'),
            ('OCUAFWCompactNativeStoreTests.exe',[BASE/f'native-stores-{device}.json',BASE/'scene-job.json'],'native-stores'),
            ('OCUAFWCompactShadowDispatchTests.exe',[LIGHTING/'provider-constants-job.json',BASE.parent/'v147-owned-pipeline/shadow-camera-results.jsonl',BASE/f'provider-constants-{device}.json'],'provider-constants'),
            ('OCUAFWNativeShadowRepeatTests.exe',[LIGHTING/'native-repeat-job.json',BASE/f'native-repeat-{device}.json'],'native-repeat'),
        ]
        for prefix in ('806c8ce','6ca35c29'):
            jobs.append(('OCUAFWMaterialNoisePrefixTests.exe',[terrain/f'shader-review/{prefix}-noise.json',BASE/f'terrain-noise-{prefix}-{device}.json'],f'terrain-noise-{prefix}'))
        for exe,args,label in jobs:run(exe,device,args,label,commands)
    assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in names}
    for pattern in ('test_afw_world_pipeline.py','test_afw_burley_coordinates.py'):
        with (BASE/f'{pattern}.txt').open('w') as log:
            subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p',pattern],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'tested-binaries.json',ids);write(BASE/'test-commands.json',commands)


def verify():
    job=prepare();old=read(PRIOR/'verification.json');previous=read(PRIOR/'scene-job.json')
    allowed={'burleyCoordinateProgram','burleyCoordinateSourceTree','candidateDefinition'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in previous.items() if k not in allowed}
    receipt=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else {}
    if receipt.get('status')=='deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup']))==item['sha256']
            expected=receipt['candidateInputSHA256'] if Path(item['path']).suffix=='.dll' else receipt['testIniSHA256']
            assert sha(Path(item['path']))==expected
        assert sha(MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==capture.ORIGINAL_CS
    sources=[]
    for item in old['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        p=Path(item['path'])
        if p.name not in CHANGED:assert sha(p)==item['sha256'],str(p)
        sources.append(p)
    assets={x['path']:x for x in old['assets']+old['reusedAssets']}
    for item in assets.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    proof=read(BASE/'v252-world-proof.json')
    assert proof['otherMatchedStagesExact'] and len(proof['frames'])==2
    for item in proof['files']:assert sha(Path(item['path']))==item['sha256']
    ids=read(BASE/'tested-binaries.json');assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in ids}
    commands=read(BASE/'test-commands.json');assert len(commands)==46
    expected=set(read(LIGHTING/'tested-binaries.json'))-{'OpenCompositeInput.dll'}|{'OCUAFWCompactPipelineTests.exe'}
    for device in ('hardware','warp'):
        assert {c['binary'] for c in commands if c['device']==device}==expected
        r=read(BASE/f'coordinates-{device}.json');assert r['passed'] and r['debugWarnings']==0
        b=r['burleyCoordinates'];assert b['passed'] and len(b['cases'])==16
        assert all(x['changedPixels']==0 for x in b['cases'] if x['candidate'])
        if device=='hardware':assert b['oldChangedPixels']>0
        m=read(BASE/f'manifest-{device}.json');assert m['passed'] and m['debugWarnings']==0 and m['manifestSHA256']==sha(BASE/'scene-job.json')
        assert m['burleyCoordinatePolicyTested'] and m['createdBurleyCoordinateShaders']==2
        assert m['deferredCoordinatePolicyTested'] and m['createdDeferredCoordinateShaders']==2
        p=read(BASE/f'numeric-pipeline-{device}.json');assert p['passed'] and p['debugWarnings']==0 and p['originalUploadsUnchanged']
    for item in read(BASE/'lighting-overlay-manifest.json')['overlayFiles']:assert sha(BASE/'lighting-overlay'/item['path'])==item['sha256']
    sources += [INPUT/'tests/AFWBurleyCoordinatesTests.h',INPUT/'tests/AFWCompactPipelineTests.cpp',Path(__file__),Path(source_patch.__file__),Path(__file__).with_name('test_afw_burley_coordinates.py')]
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);snapshots=[]
    for p in sorted(set(sources)):
        dst=folder/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    local=[p for p in BASE.glob('*.json') if p.name not in ('verification.json','deployment.json')]
    local += [BASE/'lighting-compiler-results.jsonl',BASE/'capture.request']
    local += [p for name in ('lighting-overlay','lighting-bytecode') for p in (BASE/name).rglob('*') if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=snapshots,
        assets=[dict(path=str(p),sha256=sha(p)) for p in local],reusedAssets=list(assets.values()),
        previousVerification=dict(path=str(PRIOR/'verification.json'),sha256=sha(PRIOR/'verification.json')),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V253 verified: exact HDR Burley controls on hardware/WARP, original dimensions with compact work, complete regression suite.')


def deploy():
    configure();assert not MARKER.exists();capture.deploy()
    path=BASE/'deployment.json';receipt=read(path)
    receipt['created'].append(str(MARKER));receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',connectedFrame=False,performanceMeasured=False)
    write(path,receipt);shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json');print('V253 WORLD test armed; Skyrim was not launched.')


def collect():
    configure();capture.collect();execution=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    result=world.analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']))
    headers=[r for _,r in rows if r.get('event')=='header'];job=read(BASE/'scene-job.json')
    for name in ('burley','deferred'):
        result[f'applied{name.title()}Cameras']=bool(headers) and all(r.get(f'{name}CoordinateCameras')==job[f'{name}CoordinateProgram']['cameras'] for r in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    result['burleyObservedFrames']=[r['frame'] for _,r in rows if r.get('event')=='native_lighting_audit_end' and any(s.get('stage')=='burley_sss' for s in r.get('results',[]))]
    result['complete'] &= len(result['burleyObservedFrames'])==2
    write(BASE/'world-pipeline-report.json',result);print('V253 WORLD matched pipeline:',result['complete'])


def restore():configure();capture.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
