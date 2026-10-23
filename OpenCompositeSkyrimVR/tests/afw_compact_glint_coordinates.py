"""V204: preserve native packed pixel identity for compact material glints."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_terrain_isolation as previous
from prepare_afw_glint_seed import extract
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v204-glint-coordinates'
PRIOR=previous.BASE
CATALOG=BASE.parent/'v132-native-catalog/20261002-175833-526307'
NATIVE=Path(previous.read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
read,write=previous.read,previous.write
trace=previous.trace


def analyze():
    BASE.mkdir(exist_ok=True)
    r=read(PRIOR/'terrain-isolation-report.json')
    assert r['pairedDepthResultsComplete'] and not r['missingPairedPrograms']
    assert all(x['verifiedBoundPixelSnapshots'] and not x['missing'] for x in r['materialConstants'])
    rows=[]
    for draw in r['comparisons']:
        if draw['event']!='comparison':continue
        for kind in ('results','connectedResults'):
            for eye in draw[kind]:
                for im in eye['images']:
                    rows.append(dict(ps=draw['ps'],depth=kind,eye=eye['eye'],target=im['sourceTarget'],
                                     **{k:im[k] for k in ('changedPixels','linearHDRDifference') if k in im}))
    frames=read(PRIOR/'water-material-report.json')['runs'][0]['frames']
    assert len(frames)==2 and all(x['complete'] and not x['streamReport']['failures'] for x in frames)
    evidence=dict(frames=[dict(frame=x['frame'],draws=x['streamReport']['draws']) for x in frames],
        isolatedDraws=rows,materialConstants=r['materialConstants'],performanceMeasured=False,
        conclusion='Native depth does not remove the large right-eye landscape specular mismatch. '
        'The GLINT seed hashes raw SV_Position rather than EyeStableNoiseCoord, so compact right-eye pixels select different microfacets. '
        'V204 restores only this numeric seed coordinate; it does not allocate stereo-sized render targets.')
    write(BASE/'v203-evidence.json',evidence);write(PRIOR/'interpretation.json',evidence)


def sources():
    analyze()
    for item in read(PRIOR/'overlay-manifest.json')['overlayFiles']:
        src=PRIOR/'overlay'/item['path'];assert sha(src)==item['sha256']
        dst=BASE/'overlay'/item['path'];dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(src,dst)
    p=BASE/'overlay/Lighting.hlsl';text=p.read_text()
    old='float glintNoise = Random::R1Modified(float(SharedData::FrameCount), (Random::pcg2d(uint2(input.Position.xy)) / 4294967296.0).x);'
    assert text.count(old)==1
    text=text.replace(old,'''// Glint microfacets hash native packed pixels, unlike eye-stable screen noise.
    // Preserve that identity numerically while keeping all images compact.
    float2 glintPixel = input.Position.xy;
#if defined(AFW_COMPACT_EYE) && AFW_COMPACT_EYE == 1
    glintPixel.x += AFW_COMPACT_EYE * SharedData::BufferDim.x;
#endif
    float glintNoise = Random::R1Modified(float(SharedData::FrameCount), (Random::pcg2d(uint2(glintPixel)) / 4294967296.0).x);''')
    p.write_text(text)
    write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job=read(BASE.parent/'v179-shadow-edges/camera-job.json')
    known={p['original']['sha256']:p for p in read(PRIOR/'scene-job.json')['programs']}
    catalog=read(CATALOG/'all-replay-job.json')
    job['requests']=[r for r in catalog['requests'] if r['nativeSHA256'] in known and r['recipe']['path']=='Lighting.hlsl' and
        r['recipe']['profile']=='ps_5_0' and any(m['name']=='GLINT' for m in r['recipe']['macros'])]
    assert len(job['requests'])==3 and len({r['nativeSHA256'] for r in job['requests']})==3
    for r in job['requests']:r['nativeBytecodeFile']=known[r['nativeSHA256']]['original']['path']
    job['bytecodeOutput']=str(BASE/'camera-bytecode');write(BASE/'camera-job.json',job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'overlay'),
        str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)


def prepare():
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in read(BASE/'camera-job.json')['requests']}
    rows=[json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==3 and {r['ordinal'] for r in rows}==set(requests)
    variants={}
    for r in rows:
        request=requests[r['ordinal']];h=request['nativeSHA256']
        assert r['native']['matched'] and r['native']['reproducedSHA256']==h
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        variants[h]=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']]
    changed=[]
    for p in job['programs']:
        h=p['original']['sha256']
        if h not in variants:continue
        assert p['stage']==1 and variants[h][0]['sha256']==p['cameras'][0]['sha256'],'left-eye code must be unchanged'
        assert variants[h][1]['sha256']!=p['cameras'][1]['sha256']
        p['cameras']=variants[h];changed.append(h)
    assert len(changed)==3
    tree={}
    for folder in (NATIVE,BASE/'overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();payload+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='V204 native packed glint seed identity within compact material rendering; all features retained'
    write(BASE/'scene-job.json',job)
    write(BASE/'shader-change-proof.json',dict(changedPrograms=changed,changedEyes=[1],sameRuntimeDLL=True,
        compactAllocationsUnchanged=True,performanceMeasured=False))
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def probes():
    job=prepare();old={p['original']['sha256']:p for p in read(PRIOR/'scene-job.json')['programs']}
    selected=set(read(BASE/'shader-change-proof.json')['changedPrograms'])
    for p in job['programs']:
        h=p['original']['sha256']
        if h not in selected:continue
        folder=BASE/'glint-probes'/h;folder.mkdir(parents=True,exist_ok=True);proofs=[]
        codes=[('native',p['original'])]+[(f'{name}-{eye}',q['cameras'][eye]) for name,q in [('control',old[h]),('candidate',p)] for eye in (0,1)]
        for label,code in codes:
            path=Path(code['path']);assert sha(path)==code['sha256']
            blob,proof=extract(path.read_bytes());out=folder/(label+'.dxbc');out.write_bytes(blob)
            proofs.append(dict(label=label,path=str(out),sha256=sha(out),**proof))
        write(folder/'proof.json',proofs)
        probe=dict(width=3647,height=3647,bufferHeight=3647,frame=1806,native=str(folder/'native.dxbc'),
            variants=[dict(eye=e,label=name,path=str(folder/f'{name}-{e}.dxbc')) for name in ('control','candidate') for e in (0,1)],
            pixels=[[0,0],[3646,3646],[1894,3531],[2048,2115]])
        write(folder/'job.json',probe)
        for device in ('hardware','warp'):
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWMaterialNoisePrefixTests.exe'),device,str(folder/'job.json'),str(folder/f'{device}.json')],check=True)
            result=read(folder/f'{device}.json');assert result['passed'] and not result['debugWarnings']
            for r in result['reports']:
                if r['label']=='candidate' or r['eye']==0:assert r['changed']==0 and r['maxError']==0
                else:assert r['changed']>3647*3647//2 and r['maxError']>0.1,'old right seed must reproduce failure'


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare=prepare;trace.configure=configure;trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=204;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    previous.BASE=BASE;previous.prepare=prepare
    previous.tests()
    probes()


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployed=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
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
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==trace.census.ORIGINAL_CS
    installed_sources()
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        assert sha(Path(item['path']))==item['sha256'],item['path']
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json');allowed={'programs','candidateDefinition','sourceTree'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in old.items() if k not in allowed}
    changed=set(read(BASE/'shader-change-proof.json')['changedPrograms'])
    for p,q in zip(job['programs'],old['programs']):
        if p['original']['sha256'] not in changed:assert p==q
        else:assert {k:v for k,v in p.items() if k!='cameras'}=={k:v for k,v in q.items() if k!='cameras'} and p['cameras'][0]['sha256']==q['cameras'][0]['sha256']
        for c in [p['original'],*p['cameras']]:assert sha(Path(c['path']))==c['sha256']
    assert len(job['programs'])==135 and (job['width'],job['height'])==(7294,3647)
    for p in (BASE/'overlay').rglob('*'):
        if p.is_file() and p.name!='Lighting.hlsl':assert sha(p)==sha(PRIOR/'overlay'/p.relative_to(BASE/'overlay'))
    reports=[]
    for device in ('hardware','warp'):
        for prefix in previous.PREFIXES:
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and not r['debugWarnings'],p
            if prefix=='manifest':assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['createdShaders']==405
    for folder in (BASE/'glint-probes').iterdir():
        for device in ('hardware','warp'):
            p=folder/f'{device}.json';r=read(p);reports.append(p);assert r['passed'] and not r['debugWarnings']
            for item in r['reports']:
                assert (item['changed']==0) == (item['label']=='candidate' or item['eye']==0)
    for name,h in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==h
    assert sha(INPUT/'build/vs/Release/OpenCompositeInput.dll')==prior['candidateInputSHA256']
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),Path(extract.__code__.co_filename)}
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);sources=[]
    for p in sorted(paths):
        dst=folder/p.name;shutil.copyfile(p,dst);sources.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[p for sub in ('overlay','camera-bytecode','glint-probes') for p in (BASE/sub).rglob('*') if p.is_file()]
    assets += [BASE/n for n in ('scene-job.json','known-programs.json','capture.request','overlay-manifest.json','camera-job.json',
        'camera-results.jsonl','shader-change-proof.json','tested-binaries.json','v203-evidence.json','observed-program-coverage.json',
        'scissor-native-coverage.json','sampling-negative-controls.json')]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=sources,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(inherited.values()),baseline=prior['baseline'],freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V204 verified: native glint seeds restored; same compact extents and runtime DLL.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        connectedColorFrameLimit=2,traceColorTargets=[69],comparisonColorTargets=[69,71],compareNativeDepth=True,
        connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    print('V204 armed; no game launch.')


def collect():
    previous.BASE=BASE;previous.configure=configure;previous.collect()


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('analyze','sources','compile','prepare','probes','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
