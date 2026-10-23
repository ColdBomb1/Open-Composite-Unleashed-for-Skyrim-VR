"""Preserve material noise arithmetic while retaining physically compact images."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_full_color_trace as previous
from prepare_afw_noise_prefix import extract
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v178-stochastic-coordinates'
PRIOR=previous.BASE
read=previous.read
write=previous.census.write


def sources():
    BASE.mkdir(exist_ok=True)
    manifest=read(PRIOR/'overlay-manifest.json')
    for item in manifest['overlayFiles']:
        p=PRIOR/'overlay'/item['path'];assert sha(p)==item['sha256']
        dst=BASE/'overlay'/item['path'];dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,dst)
    p=BASE/'overlay/Common/VR.hlsli';s=p.read_text()
    start=s.index('\tfloat2 EyeStableNoiseCoord(');brace=s.index('{',start);end=brace+1;depth=1
    while depth:
        depth+=(s[end]=='{')-(s[end]=='}');end+=1
    body=s[brace+1:end-1]
    replacement='''
#if AFW_COMPACT_DOMAIN
        // Noise is discontinuous: retain the native packed-coordinate round
        // trip and runtime eye test so the compiler preserves its arithmetic.
        // This changes numbers only, never texture allocation or draw count.
        float2 packedPixel = sbsPixel + float2(AFW_COMPACT_EYE * bufferDim.x, 0);
        float2 packedUV = packedPixel / float2(2 * bufferDim.x, bufferDim.y);
        uint packedEye = packedUV.x >= 0.5 ? 1 : 0;
        packedUV.x = 2 * packedUV.x - packedEye;
        return packedUV * bufferDim;
#else
'''+body+'\n#endif\n\t'
    p.write_text(s[:brace+1]+replacement+s[end-1:])
    write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(),sha256=sha(p)) for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job=read(BASE.parent/'v167-connected-raster-phase/camera-job.json')
    job['requests']=[r for r in job['requests'] if r['recipe']['profile']=='ps_5_0' and r['recipe']['path']=='Lighting.hlsl']
    assert job['requests']
    job['bytecodeOutput']=str(BASE/'camera-bytecode');write(BASE/'camera-job.json',job)
    return job


def compile():
    sources()
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),native,str(BASE/'overlay'),str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)


def probe_program(native_hash, folder):
    folder.mkdir(exist_ok=True)
    program=next(p for p in read(PRIOR/'scene-job.json')['programs'] if p['original']['sha256']==native_hash)
    requests={r['ordinal']:r for r in read(BASE/'camera-job.json')['requests']}
    compiled=[json.loads(s) for s in (BASE/'camera-results.jsonl').read_text().splitlines()]
    candidate=next(r for r in compiled if requests[r['ordinal']]['nativeSHA256']==native_hash)
    assert candidate['native']['matched'] and all(v['compiled'] and v['compatibleABI'] for v in candidate['variants'])
    pairs=[('native',program['original'])]
    for eye in range(2):
        pairs += [(f'control-{eye}',program['cameras'][eye]),(f'candidate-{eye}',dict(path=candidate['variants'][eye]['bytecodeFile'],sha256=candidate['variants'][eye]['sha256']))]
    proofs=[]
    for label,code in pairs:
        assert sha(Path(code['path']))==code['sha256']
        blob,proof=extract(Path(code['path']).read_bytes());p=folder/(label+'.dxbc');p.write_bytes(blob)
        proofs.append(dict(label=label,path=str(p),sha256=sha(p),**proof))
    write(folder/'proof.json',proofs)
    job=dict(width=3647,height=2048,bufferHeight=3647,frame=0,native=str(folder/'native.dxbc'),
        variants=[dict(eye=e,label=label,path=str(folder/f'{label}-{e}.dxbc')) for label in ('control','candidate') for e in range(2)],
        pixels=[[2304,1277],[3109,1583],[2238,1308],[2145,1269],[2360,1713],[3369,860],[2491,1982]])
    write(folder/'job.json',job)
    for device in ('hardware','warp'):
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWMaterialNoisePrefixTests.exe'),device,str(folder/'job.json'),str(folder/f'{device}.json')],check=True)


def probe():
    hashes=[p['original']['sha256'] for p in read(PRIOR/'scene-job.json')['programs']]
    for prefix in ('ce1a9a','224441','806c8c','6ca35c'):
        h=next(h for h in hashes if h.startswith(prefix))
        probe_program(h,BASE/('prefix-probe' if prefix=='ce1a9a' else 'prefix-probe-'+prefix))


def prepare():
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in read(BASE/'camera-job.json')['requests']}
    rows=[json.loads(s) for s in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(requests) and {r['ordinal'] for r in rows}==set(requests)
    variants={}
    for r in rows:
        request=requests[r['ordinal']];h=request['nativeSHA256']
        assert 'error' not in r and r['recipe']==request['recipe'] and r['native']['matched'] and r['native']['reproducedSHA256']==h
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        pair=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']]
        if h in variants:assert variants[h]==pair
        variants[h]=pair
    changed=[]
    for p in job['programs']:
        h=p['original']['sha256']
        if h in variants:
            assert p['stage']==1
            if [x['sha256'] for x in p['cameras']]!=[x['sha256'] for x in variants[h]]:
                p['cameras']=variants[h];changed.append(h)
    assert len(variants)==26 and changed
    tree={}
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    for folder in (Path(native),BASE/'overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();payload+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='V177 with native stochastic-coordinate arithmetic in Lighting pixel shaders; unchanged compact allocations and native-raster placement'
    job['noiseCoordinateCorrection']=True
    write(BASE/'scene-job.json',job)
    write(BASE/'shader-change-proof.json',dict(changedPrograms=changed,compiledPrograms=len(variants),totalPrograms=len(job['programs']),
        sameRuntimeDLL=True,renderedResolutionUnchanged=True,performanceMeasured=False))
    for name in ('known-programs.json','capture.request','producer-coverage.json'):
        shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.prepare=prepare;previous.configure=configure
    previous.color.TARGETS=previous.TARGETS;previous.mixed.BASE=BASE
    previous.census.VERSION=178;previous.census.ARTIFACT=BASE;previous.census.verify=verify


def tests():
    configure();previous.tests()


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
        assert sha(previous.mixed.MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==previous.census.ORIGINAL_CS
    installed=installed_sources()
    assert sha(INPUT/'build/vs/Release/OpenCompositeInput.dll')==prior['candidateInputSHA256']
    allowed={'CMakeLists.txt','AFWObservedSceneConstantsTests.cpp','AFWCompactFeatureFixture.h'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in allowed:assert sha(Path(item['path']))==item['sha256'],item['path']
    for item in prior['assets']+prior['reusedAssets']:assert sha(Path(item['path']))==item['sha256']
    original={p['original']['sha256']:p for p in read(PRIOR/'scene-job.json')['programs']}
    changes=set(read(BASE/'shader-change-proof.json')['changedPrograms'])
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
        if p['original']['sha256'] not in changes:assert p==original[p['original']['sha256']]
    assert len(job['programs'])==105 and job['width']==7294 and job['height']==3647
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','depth-chain','compute-chain','post-chain','resource-map','passive','native-mirror','native-resource','color-trace','full-color-trace','pattern','pattern-active'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['fullResolutionColorTraceTested'] and r['twoConnectedWorldFramesTested']
            if prefix=='full-color-trace':assert r['cpuThresholdReferenceTested'] and r['fullResolutionTested']
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
        for folder in sorted(BASE.glob('prefix-probe*')):
            path=folder/f'{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0 and r['width']==3647 and r['height']==2048 and r['bufferHeight']==3647 and r['frame']==0
            for row in r['reports']:
                if row['label']=='candidate':assert row['changed']==0 and row['maxError']==0 and row['thresholdDecisionsChanged']==0
                else:assert row['changed']>0 and row['thresholdDecisionsChanged']>0
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),Path(__file__).with_name('prepare_afw_noise_prefix.py'),
        INPUT/'tests/AFWCompactFeatureFixture.h',INPUT/'tests/AFWMaterialNoisePrefixTests.cpp',INPUT/'tests/AFWObservedSceneConstantsTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','shader-change-proof.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json')]
    assets+=list((BASE/'overlay').rglob('*'))+list((BASE/'camera-bytecode').glob('*.dxbc'))
    assets += [p for folder in BASE.glob('prefix-probe*') for p in folder.glob('*')]
    assets=[p for p in assets if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=prior['assets']+prior['reusedAssets'],baseline=prior['baseline'],installedSourcesUnchanged=len(installed),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        freshValidationReports=len(reports),wholePipelineReady=False,performanceMeasured=False))
    print('V178 verified: 26 runtime checks plus eight compiled-noise checks; original runtime and resolution preserved.')


def deploy():
    configure();previous.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(previous.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=previous.settled.TRIGGER,
        nativeRasterCoordinates=True,connectedColorTargets=previous.TARGETS,connectedColorFrameLimit=2,
        traceColorDraws=True,traceColorFullResolution=True,noiseCoordinateCorrection=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',previous.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(previous.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V178 armed; no game launch.')


def collect():
    configure();previous.collect()


def restore():
    configure();previous.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('compile','probe','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
