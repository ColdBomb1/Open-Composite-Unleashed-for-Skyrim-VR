"""V179: bound compact shadow reads and cover all observed material variants."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_stochastic_coordinates as noise
import afw_compact_full_color_trace as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v179-shadow-edges'
PRIOR=noise.BASE
CATALOG=BASE.parent/'v132-native-catalog/20261002-175833-526307'
NATIVE=Path(noise.read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])
CAPTURE=PRIOR/'runtime/135424-2051338000/execution.jsonl'
read=noise.read
write=noise.write


def coverage(job):
    rows=[json.loads(line) for line in CAPTURE.open()]
    states={r['id']:r for r in rows if r['event']=='state'}
    slots=next(r['slots'] for r in rows if r['event']=='native_targets' and r['phase']==3)
    targets={s['resource'] for s in slots if s['kind']==0 and s['target'] in previous.TARGETS}
    known={p['original']['sha256'] for p in job['programs']}
    missing=Counter();writes=0
    for r in rows:
        if r['event']!='command' or r['phase']!=3:continue
        state=states[r['state']]
        if not any(o and o['resource'] in targets for o in state.get('outputs',[])):continue
        writes+=1
        for stage in ('vs','ps'):
            h=(state.get(stage) or {}).get('sha256')
            if h and h not in known:missing[(stage,h)]+=1
    return dict(capture=str(CAPTURE),captureSHA256=sha(CAPTURE),boundDraws=writes,
                missing=[dict(stage=stage,sha256=h,draws=n) for (stage,h),n in sorted(missing.items())])


def sources():
    BASE.mkdir(exist_ok=True)
    for item in read(PRIOR/'overlay-manifest.json')['overlayFiles']:
        src=PRIOR/'overlay'/item['path'];assert sha(src)==item['sha256']
        dst=BASE/'overlay'/item['path'];dst.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(src,dst)
    name='ScreenSpaceShadows/ScreenSpaceShadows.hlsli'
    text=(NATIVE/name).read_text()
    old='return ScreenSpaceShadowsTexture.Load(int3(int2(screenPosition.xy + 0.5f), 0)).x;'
    assert text.count(old)==1
    text=text.replace(old,'''int2 pixel = int2(screenPosition.xy + 0.5f);
#if AFW_COMPACT_DOMAIN
        // SV_Position is already pixel centered. Preserve interior addressing
        // while preventing the legacy +0.5 from loading outside this eye.
        // The packed image previously leaked the other eye at its inner edge.
        uint width, height;
        ScreenSpaceShadowsTexture.GetDimensions(width, height);
        pixel = clamp(pixel, int2(0, 0), int2(width, height) - 1);
#endif
        return ScreenSpaceShadowsTexture.Load(int3(pixel, 0)).x;''')
    (BASE/'overlay'/name).write_text(text)
    write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(),sha256=sha(p))
        for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job=read(PRIOR/'camera-job.json');old=coverage(read(PRIOR/'scene-job.json'))
    write(BASE/'prior-coverage.json',old)
    assert len(old['missing'])==4 and all(r['stage']=='ps' for r in old['missing'])
    catalog=read(CATALOG/'all-replay-job.json')
    for item in old['missing']:
        request=next(r for r in catalog['requests'] if r['nativeSHA256']==item['sha256'])
        assert request['recipe']['path']=='Lighting.hlsl' and request['recipe']['profile']=='ps_5_0'
        code=CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f"{item['sha256']}.dxbc"
        assert sha(code)==item['sha256']
        request['nativeBytecodeFile']=str(code)
        job['requests'].append(request)
    job['bytecodeOutput']=str(BASE/'camera-bytecode');write(BASE/'camera-job.json',job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(NATIVE),str(BASE/'overlay'),
        str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)


def prepare():
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in read(BASE/'camera-job.json')['requests']}
    rows=[json.loads(line) for line in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(requests) and {r['ordinal'] for r in rows}==set(requests)
    variants={};recipes={}
    for r in rows:
        request=requests[r['ordinal']];h=request['nativeSHA256']
        assert 'error' not in r and r['recipe']==request['recipe'] and r['native']['matched'] and r['native']['reproducedSHA256']==h
        assert [v['eye'] for v in r['variants']]==[0,1]
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        pair=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']]
        if h in variants:assert variants[h]==pair
        variants[h]=pair;recipes[h]=r['recipe']
    existing={p['original']['sha256']:p for p in job['programs']};changed=[];added=[]
    for h,pair in variants.items():
        if h in existing:
            p=existing[h];assert p['stage']==1
            if [x['sha256'] for x in p['cameras']]!=[x['sha256'] for x in pair]:
                p['cameras']=pair;changed.append(h)
        else:
            original=CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc';assert sha(original)==h
            recipe=hashlib.sha256(json.dumps(recipes[h],sort_keys=True,separators=(',',':')).encode()).hexdigest()
            job['programs'].append(dict(original=dict(path=str(original),sha256=h),cameras=pair,stage=1,recipe=recipe));added.append(h)
    assert len(variants)==30 and len(added)==4 and changed and len(job['programs'])==109
    tree={}
    for folder in (NATIVE,BASE/'overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    payload=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();payload+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='V178 with bounded same-eye shadow loads and all four observed missing Lighting pixel shaders'
    job['boundedShadowReads']=True
    write(BASE/'scene-job.json',job)
    report=coverage(job);assert not report['missing'];write(BASE/'producer-coverage.json',report)
    write(BASE/'shader-change-proof.json',dict(changedPrograms=changed,addedPrograms=added,compiledPrograms=len(variants),
        totalPrograms=len(job['programs']),sameRuntimeDLL=True,renderedResolutionUnchanged=True,performanceMeasured=False))
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    previous.BASE=BASE;previous.PRIOR=PRIOR;previous.prepare=prepare;previous.configure=configure
    previous.color.TARGETS=previous.TARGETS;previous.mixed.BASE=BASE
    previous.census.VERSION=179;previous.census.ARTIFACT=BASE;previous.census.verify=verify


def probe():
    for device in ('hardware','warp'):
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactShadowEdgeTests.exe'),device,str(NATIVE),
            str(BASE/'overlay'),str(BASE/f'shadow-edges-{device}.json')],check=True)
    noise.BASE=BASE;noise.PRIOR=PRIOR
    noise.probe()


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
    installed=installed_sources();assert sha(INPUT/'build/vs/Release/OpenCompositeInput.dll')==prior['candidateInputSHA256']
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name!='CMakeLists.txt':assert sha(Path(item['path']))==item['sha256'],item['path']
    reused={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in reused.values():assert sha(Path(item['path']))==item['sha256']
    original={p['original']['sha256']:p for p in read(PRIOR/'scene-job.json')['programs']}
    proof=read(BASE/'shader-change-proof.json');changes=set(proof['changedPrograms']+proof['addedPrograms'])
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
        if p['original']['sha256'] not in changes:assert p==original[p['original']['sha256']]
    assert job['width']==7294 and job['height']==3647 and job['noiseCoordinateCorrection'] and job['boundedShadowReads']
    old_overlay={x['path']:x['sha256'] for x in read(PRIOR/'overlay-manifest.json')['overlayFiles']}
    new_overlay={x['path']:x['sha256'] for x in read(BASE/'overlay-manifest.json')['overlayFiles']}
    assert set(new_overlay)-set(old_overlay)=={'ScreenSpaceShadows/ScreenSpaceShadows.hlsli'}
    assert all(new_overlay[name]==h for name,h in old_overlay.items())
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','depth-chain','compute-chain','post-chain','resource-map','passive','native-mirror',
                       'native-resource','color-trace','full-color-trace','pattern','pattern-active','shadow-edges'):
            path=BASE/f'{prefix}-{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['fullResolutionColorTraceTested'] and r['twoConnectedWorldFramesTested']
            if prefix=='full-color-trace':assert r['cpuThresholdReferenceTested'] and r['fullResolutionTested']
            if prefix=='post-chain':assert r['connectedPostChainTested'] and r['finalCompositionTested'] and r['uiBoundaryTested']
            if prefix=='shadow-edges':assert r['nativeCrossEyeReadReproduced'] and len(r['cases'])==12 and all(c['outOfBoundsCorrected'] for c in r['cases'])
        for folder in sorted(BASE.glob('prefix-probe*')):
            path=folder/f'{device}.json';r=read(path);reports.append(path)
            assert r['passed'] and r['debugWarnings']==0
            assert all(x['changed']==0 and x['maxError']==0 and x['thresholdDecisionsChanged']==0 for x in r['reports'])
    assert len(reports)==36
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'tests/AFWCompactShadowEdgeTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/name for name in ('scene-job.json','shader-change-proof.json','known-programs.json','capture.request',
        'producer-coverage.json','prior-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json','shadow-edge-evidence.json')]
    assets+=list((BASE/'overlay').rglob('*'))+list((BASE/'camera-bytecode').glob('*.dxbc'))
    assets+=[p for folder in BASE.glob('prefix-probe*') for p in folder.glob('*')]
    assets=[p for p in assets if p.is_file()]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        reusedAssets=list(reused.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        freshValidationReports=len(reports),wholePipelineReady=False,performanceMeasured=False))
    print('V179 verified: 36 checks, all four missing variants covered, runtime and resolution preserved.')


def deploy():
    configure();previous.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(previous.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=previous.settled.TRIGGER,
        nativeRasterCoordinates=True,connectedColorTargets=previous.TARGETS,connectedColorFrameLimit=2,
        traceColorDraws=True,traceColorFullResolution=True,boundedShadowReads=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',previous.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(previous.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V179 armed; no game launch.')


def collect():
    configure();previous.collect()


def restore():
    configure();previous.census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('compile','prepare','probe','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
