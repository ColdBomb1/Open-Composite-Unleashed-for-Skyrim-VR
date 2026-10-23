"""V206: qualify native-coordinate rasterization into compact ordered outputs."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_vertex_transport as previous
import afw_compact_glint_coordinates as glint
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v206-native-stores'
PRIOR=previous.BASE
trace=previous.trace
read,write=previous.read,previous.write
CHANGED={'CMakeLists.txt','AFWCompactSceneInputs.h','AFWCompactSceneTrial.h'}
JOB_CHANGES=set()


def evidence():
    results=[]
    for name in ('raster-replay-hardware.json','raster-nativeUav.json','raster-nativeRov.json',
                 'raster-nativeRovState.json','raster-originSweep.json','raster-originSweep-warp.json'):
        p=PRIOR/name;r=read(p);assert r['complete'] and not r['debugWarnings']
        groups={}
        for x in r['reports']:
            key=(x['eye'],str(x.get('origin','default')),x.get('trial','default'))
            q=groups.setdefault(key,dict(eye=key[0],origin=key[1],trial=key[2],rows=0,
                differentRows=0,changedPixels=0,coverageDifferences=0,maxAbsoluteError=0.0))
            q['rows']+=1;q['differentRows']+=bool(x['changedPixels']);q['changedPixels']+=x['changedPixels']
            q['coverageDifferences']+=x['coverageDifferences'];q['maxAbsoluteError']=max(q['maxAbsoluteError'],x['maxAbsoluteError'])
        if name in ('raster-nativeRov.json','raster-nativeRovState.json'):
            assert len(r['reports'])==144 and all(not x['changedPixels'] and not x['nonfiniteComponents'] for x in r['reports'])
        results.append(dict(file=str(p),sha256=sha(p),groups=list(groups.values())))
    write(BASE/'v205-raster-evidence.json',dict(results=results,originalMaterialExecuted=False,depthTest=False,
        performanceMeasured=False,conclusion='Identical post-VS values still interpolate differently after viewport translation. '
        'Preserving native raster coordinates and ordered compact writes matched both captured streams exactly. '
        'The actual material and depth behavior must now be verified separately.'))


def sources():
    BASE.mkdir(exist_ok=True)
    if not (BASE/'overlay').exists():shutil.copytree(PRIOR/'overlay',BASE/'overlay')
    if not (BASE/'store-overlay').exists():shutil.copytree(PRIOR/'overlay',BASE/'store-overlay')
    source=(PRIOR/'overlay/Lighting.hlsl').read_text()
    # Only compact variants are wrapped. The source-matched native compiler
    # control still uses the immutable original source tree.
    source=source.replace('input.Position.x -= 1.0;', 'input.Position.x -= SharedData::BufferDim.x;')
    prefix='#if defined(PSHADER) && defined(AFW_COMPACT_EYE)\n#define main AFWOriginalMain\n#endif\n'
    fields=['Diffuse','MotionVectors','NormalGlossiness','Albedo','Specular','Reflectance','Masks','Masks2']
    suffix='\n#if defined(PSHADER) && defined(AFW_COMPACT_EYE)\n#undef main\n'
    for i in range(8):suffix+=f'RasterizerOrderedTexture2D<float4> AFWNativeStore{i} : register(u{i});\n'
    # UAV stores happen inside the pixel shader. Cull depth failures before
    # entering it, rather than relying on the later fixed-function RTV test.
    suffix+='[earlydepthstencil]\nvoid main(PS_INPUT input, bool frontFace : SV_IsFrontFace) {\n'
    suffix+='  uint2 outputPixel = uint2(input.Position.xy) - uint2(AFW_COMPACT_EYE * SharedData::BufferDim.x, 0);\n'
    suffix+='  PS_OUTPUT value = AFWOriginalMain(input, frontFace);\n'
    for i,field in enumerate(fields):suffix+=f'  AFWNativeStore{i}[outputPixel] = value.{field};\n'
    suffix+='}\n#endif\n'
    (BASE/'store-overlay/Lighting.hlsl').write_text(prefix+source+suffix)
    write(BASE/'store-overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'store-overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'store-overlay').rglob('*')) if p.is_file()]))
    job=read(PRIOR/'scene-job.json');selected={x['ps'] for x in job['cases']};programs={p['original']['sha256']:p for p in job['programs']}
    compilerJob=read(glint.CATALOG/'all-replay-job.json')
    compilerJob['requests']=[r for r in compilerJob['requests'] if r['nativeSHA256'] in selected]
    assert len(compilerJob['requests'])==2
    for r in compilerJob['requests']:
        assert r['recipe']['path']=='Lighting.hlsl' and r['recipe']['profile']=='ps_5_0'
        assert any(m['name']=='DEFERRED' for m in r['recipe']['macros'])
        r['nativeBytecodeFile']=programs[r['nativeSHA256']]['original']['path']
    compilerJob['bytecodeOutput']=str(BASE/'store-bytecode');write(BASE/'store-compiler-job.json',compilerJob)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(glint.NATIVE),str(BASE/'store-overlay'),
        str(BASE/'store-compiler-job.json'),str(BASE/'store-overlay-manifest.json'),str(BASE/'store-compiler-results.jsonl')],check=True)


def prepare():
    BASE.mkdir(exist_ok=True)
    evidence()
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in read(BASE/'store-compiler-job.json')['requests']}
    programs={p['original']['sha256']:p for p in job['programs']};comparisons=[]
    for line in (BASE/'store-compiler-results.jsonl').read_text().splitlines():
        row=json.loads(line);assert row['native']['matched'] and 'error' not in row
        assert all(v['compiled'] and not v['compatibleABI'] for v in row['variants'])
        for v in row['variants']:
            stores=[x for x in v['resources'] if x['name'].startswith('AFWNativeStore')]
            assert len(stores)==8 and {x['slot'] for x in stores}==set(range(8))
            assert sha(Path(v['bytecodeFile']))==v['sha256']
        p=dict(programs[requests[row['ordinal']]['nativeSHA256']])
        p['nativeStores']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in row['variants']];comparisons.append(p)
    assert len(comparisons)==2
    job.update(candidateDefinition='V206 isolated native-coordinate ordered compact material outputs; native depth reference; no live frame ownership',
        captureSceneVertices=False,comparisonNativeDepth=True,compareNativeDepth=True,comparisonPrograms=comparisons)
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request','overlay-manifest.json','shader-change-proof.json','v204-evidence.json'):
        shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare=prepare;trace.configure=configure;trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=206;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    # Retest the unchanged connected bank plus the new isolated writer.
    previous.BASE=BASE;previous.prepare=prepare;previous.tests()
    exe=INPUT/'build/vs/Release/OCUAFWCompactNativeStoreTests.exe'
    for device in ('hardware','warp'):
        subprocess.run([str(exe),device,str(BASE/f'native-stores-{device}.json'),str(BASE/'scene-job.json')],check=True)
    ids=read(BASE/'tested-binaries.json');ids[exe.name]=sha(exe);write(BASE/'tested-binaries.json',ids)


def verify():
    job=prepare();prior=read(PRIOR/'verification.json');receipt=BASE/'deployment.json';deployed=read(receipt) if receipt.exists() else None
    if deployed and deployed['status']=='deployed':
        originals={x['path']:x for x in deployed['originals']}
        for item in prior['baseline']:
            p=Path(item['path']);old=originals.get(str(p))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(p)==deployed['candidateInputSHA256' if p.suffix=='.dll' else 'testIniSHA256']
            else:assert sha(p)==item['sha256']
        assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==trace.census.ORIGINAL_CS
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in CHANGED:assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json');allowed={'candidateDefinition','captureSceneVertices','comparisonNativeDepth','compareNativeDepth','comparisonPrograms'}|JOB_CHANGES
    assert {k:v for k,v in old.items() if k not in allowed}=={k:v for k,v in job.items() if k not in allowed}
    assert job['comparisonNativeDepth'] and job['compareNativeDepth'] and not job['captureSceneVertices']
    assert len(job['comparisonPrograms'])==2 and len(job['programs'])==135
    for p in job['programs']+job['comparisonPrograms']:
        for code in [p['original'],*p['cameras'],*p.get('nativeStores',[])]:assert sha(Path(code['path']))==code['sha256']
    for p in (BASE/'overlay').rglob('*'):
        if p.is_file():assert sha(p)==sha(PRIOR/'overlay'/p.relative_to(BASE/'overlay'))
    for item in read(BASE/'store-overlay-manifest.json')['overlayFiles']:
        assert sha(BASE/'store-overlay'/item['path'])==item['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in previous.previous.previous.PREFIXES:
            p=BASE/f'{prefix}-{device}.json';r=read(p);assert r['passed'] and not r['debugWarnings'];reports.append(p)
            if prefix=='manifest':assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['createdShaders']==405
        for prefix in ('vertex-transport','native-stores'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);assert r['passed'] and not r['debugWarnings'];reports.append(p)
        store=read(BASE/f'native-stores-{device}.json');assert store['orderedOverlappingTriangles'] and store['bindingsRestored'] and store['originalFeatureLevelRestored']
        assert store['depthRejectedPixelsPreserved'] and store['mixedOutputFormats']>=5 and store['actualMaterialShaders']==4
    for folder in (BASE/'glint-probes').iterdir():
        for device in ('hardware','warp'):
            p=folder/f'{device}.json';r=read(p);reports.append(p);assert r['passed'] and not r['debugWarnings']
            for x in r['reports']:
                if x['label']=='candidate' or x['eye']==0:assert x['changed']==0 and x['maxError']==0
                else:assert x['changed']>3647*3647//2 and x['maxError']>.1
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactNativeStore.h',INPUT/'tests/AFWCompactNativeStoreTests.cpp',INPUT/'tests/AFWCompactVertexRasterReplay.cpp'}
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);snapshots=[]
    for p in sorted(paths):
        dst=folder/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','store-compiler-job.json','store-compiler-results.jsonl','store-overlay-manifest.json','tested-binaries.json',
        'known-programs.json','capture.request','overlay-manifest.json','shader-change-proof.json','v204-evidence.json','v205-raster-evidence.json',
        'observed-program-coverage.json','scissor-native-coverage.json','sampling-negative-controls.json')]
    assets += [p for sub in ('store-bytecode','overlay','store-overlay','glint-probes','vertex-transport-hardware-streams','vertex-transport-warp-streams') for p in (BASE/sub).rglob('*') if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=snapshots,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),freshValidationReports=len(reports),wholePipelineReady=False,performanceMeasured=False))
    print('V206 verified: isolated native raster coordinates with ordered compact stores; normal connected bank unchanged.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json');r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request');shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    print('V206 armed; no game launch.')


def collect():
    glint.BASE=BASE;glint.configure=configure;glint.collect()
    report=read(BASE/'terrain-isolation-report.json');selected={x['ps'] for x in read(BASE/'scene-job.json')['cases']}
    comparisons=[x for x in report['comparisons'] if x['event']=='comparison']
    def complete(x):
        if x.get('comparisonMode')!='native_raster_stores_vs_translated_raster_native_depth' or x.get('connectedFailure'):return False
        if not x.get('bothEyesExercised'):return False
        if not x.get('comparisonPipeline',{}).get('nativeRasterStores'):return False
        if 'current native stereo' not in x['comparisonPipeline'].get('depthSource',''):return False
        for name in ('results','connectedResults'):
            if {e['eye'] for e in x.get(name,[])}!={0,1}:return False
            for eye in x[name]:
                targets={i['sourceTarget']['target'] for i in eye['images'] if i.get('available') and i['sourceTarget'].get('kind')==0}
                if not {69,71}<=targets:return False
        return True
    missing=sorted(selected-{x['ps'] for x in comparisons if complete(x)})
    write(BASE/'native-stores-report.json',dict(complete=bool(comparisons) and not missing and all(complete(x) for x in comparisons),
        missingPrograms=missing,comparisons=report['comparisons'],materialConstants=report['materialConstants'],
        comparison='Both paths use current native depth; connectedResults is the isolated native-coordinate ordered writer.',
        performanceMeasured=False,wholePipelineReady=False))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
