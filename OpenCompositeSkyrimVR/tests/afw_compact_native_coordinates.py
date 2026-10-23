"""V170: preserve native vertex placement on one-eye raster attachments.

Connect through MAIN/SSS/deferred over two frames. No stereo-sized output
allocation and no extra instances. This is offscreen correctness, not timing.
"""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_compute_temporal as previous
import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v170-native-coordinates'
PRIOR=previous.BASE
SHADERS=BASE.parent/'v168-connected-compute'
read=settled.read
FAMILIES={'Lighting.hlsl','Utility.hlsl','Effect.hlsl','Water.hlsl','Sky.hlsl','RunGrass.hlsl','DistantTree.hlsl'}


def sources():
    BASE.mkdir(parents=True,exist_ok=True)
    bank=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')
    overlay=BASE/'overlay'
    for item in read(SHADERS/'overlay-manifest.json')['overlayFiles']:
        source=SHADERS/'overlay'/item['path'];assert sha(source)==item['sha256']
        destination=overlay/item['path'];destination.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(source,destination)
    path=overlay/'Common/VR.hlsli'
    source=path.read_text()
    block='''#if AFW_COMPACT_DOMAIN
        vsout.VRPosition = clipPos;
        vsout.ClipDistance = vsout.CullDistance = 1.0f;
        return vsout;
#endif'''
    assert source.count(block)==1
    source=source.replace(block,'''// V170: preserve native clip-space placement and clip/cull planes.
        // The single-eye raster viewport translates this camera into W x H.
        // Physical-eye specialization and half-instance drawing remain active.''')
    path.write_text(source)
    census.write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(overlay).as_posix(),sha256=sha(p)) for p in sorted(overlay.rglob('*')) if p.is_file()]))
    original=read(PRIOR/'scene-job.json')
    wanted={p['original']['sha256'] for p in original['programs'] if p['stage']==0}
    catalog=read(BASE.parent/'v167-connected-raster-phase/camera-job.json')
    selected={r['nativeSHA256']:r for r in catalog['requests'] if r['nativeSHA256'] in wanted and r['recipe']['path'] in FAMILIES}
    assert len(selected)==43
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
            p['nativeRasterCoordinates']=True
    assert sum(p.get('nativeRasterCoordinates',False) for p in job['programs'])==43
    tree={}
    for folder in (Path(bank['nativeSource']),BASE/'overlay'):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    blob=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();blob+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(blob).hexdigest()
    job['candidateDefinition']='native clip-space arithmetic on single-eye attachments; connected MAIN/SSS/deferred over two frames; explicit motion seed remains'
    census.write(BASE/'scene-job.json',job)
    return job


def tests():
    prepare();binary=INPUT/'build/vs/Release'
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    for device in ('hardware','warp'):
        for exe,args in (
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
    audit=read(BASE/'placement-capture-audit.json')
    assert audit['checkedWorldDraws']>4000 and audit['missing']==0
    assert len(audit['placements'])==1 and audit['placements'][0]['stereo']==1 and audit['placements'][0]['eyeOffsets']==[-.5,.5]
    changed={'AFWCompactSceneInputs.h','AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactRasterPhaseStore.h',
        'AFWCompactDepthChainTests.cpp','AFWCompactSceneTrialTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','depth-chain','compute-chain','passive'):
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
            if prefix=='passive':assert sha(p)==sha(PRIOR/p.name)
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactNativeRaster.h'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json','compiled-sources.json','placement-capture-audit.json')]
    assets += [Path(c['path']) for p in job['programs'] if p.get('nativeRasterCoordinates') for c in p['cameras']]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(installed),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))


def configure():
    color.TARGETS=previous.TARGETS
    mixed.BASE=BASE;census.VERSION=170;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        nativeRasterCoordinates=True,connectedColorTargets=previous.TARGETS,connectedColorFrameLimit=2,
        connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V170 native-coordinate test armed; no game launch.')


def collect():
    color.BASE=BASE;color.configure=configure;color.collect()
    reports=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        reports.append(dict(path=str(p),**previous.summarize([json.loads(line) for line in p.open()])))
    census.write(BASE/'compute-chain-report.json',dict(runs=reports,wholePipelineReady=False,performanceMeasured=False))


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('compile','prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
