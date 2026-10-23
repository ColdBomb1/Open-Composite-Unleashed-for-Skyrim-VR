"""V167: keep connected depth and color on the same native raster-quad phase.

Retain one-column padded outputs across draws; expose logical images only at
consumer boundaries. Fixed odd-width specialization, full resolution. No timing claim.
"""
import argparse
from datetime import datetime
import hashlib
import struct
import subprocess
import json
from pathlib import Path
import shutil
import re

import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v167-connected-raster-phase'
PRIOR=BASE.parent/'v166-raster-phase'
SHADING=BASE.parent/'v165-connected-shading'
OVERLAY=BASE/'overlay'
TARGETS=color.TARGETS
read=settled.read


def sources():
    BASE.mkdir(parents=True,exist_ok=True)
    bank=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')
    manifest=read(SHADING/'overlay-manifest.json')
    for item in manifest['overlayFiles']:
        source=SHADING/'overlay'/item['path'];assert sha(source)==item['sha256']
        destination=OVERLAY/item['path'];destination.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(source,destination)
    job=read(SHADING/'camera-job.json')
    fields={'Lighting.hlsl':'Position','DistantTree.hlsl':'Position','Effect.hlsl':'Position',
        'Sky.hlsl':'Position','Utility.hlsl':'PositionCS','RunGrass.hlsl':'HPosition',
        'ISHDR.hlsl':'Position','ISSAOComposite.hlsl':'Position','ISWaterBlend.hlsl':'Position'}
    families={r['recipe']['path'] for r in job['requests'] if r['recipe']['profile']=='ps_5_0'}
    assert families==set(fields)|{'Water.hlsl'}
    inherited={item['path'] for item in manifest['overlayFiles']}
    for name in sorted(families):
        destination=OVERLAY/name
        if name not in inherited:shutil.copyfile(Path(bank['nativeSource'])/name,destination)
        source=destination.read_text()
        def patch(match):
            # Water's UNDERWATERMASK permutation has Position; world water
            # has HPosition. No new cbuffer or resource ABI is introduced.
            expression=("#if defined(UNDERWATERMASK)\n    input.Position.x -= 1.0;\n#else\n    input.HPosition.x -= 1.0;\n#endif" if name=='Water.hlsl' else '    input.'+fields[name]+'.x -= 1.0;')
            return match[0]+'\n#if defined(AFW_COMPACT_EYE) && AFW_COMPACT_EYE == 1\n'+expression+'\n#endif\n'
        source,count=re.subn(r'PS_OUTPUT main\(PS_INPUT input(?:, bool frontFace : SV_IsFrontFace)?\)\s*\{',patch,source)
        assert count==(2 if name in ('Water.hlsl','RunGrass.hlsl') else 1),(name,count)
        destination.write_text(source)
    census.write(BASE/'overlay-manifest.json',dict(overlayFiles=[dict(path=p.relative_to(OVERLAY).as_posix(),sha256=sha(p)) for p in sorted(OVERLAY.rglob('*')) if p.is_file()]))
    job['bytecodeOutput']=str(BASE/'camera-bytecode')
    census.write(BASE/'camera-job.json',job)
    return bank,job


def compile():
    bank,job=sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),bank['nativeSource'],
        str(OVERLAY),str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),
        str(BASE/'camera-results.jsonl')],check=True)
    prepare()


def prepare():
    bank,camera=sources();receipt=read(PRIOR/'verification.json')
    for name in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json'):
        source=PRIOR/name
        expected=next(x['sha256'] for x in receipt['assets'] if Path(x['path'])==source)
        assert sha(source)==expected
        if name!='scene-job.json':shutil.copyfile(source,BASE/name)
    job=read(PRIOR/'scene-job.json');requests={r['ordinal']:r for r in camera['requests']}
    rows=[json.loads(line) for line in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(requests) and {r['ordinal'] for r in rows}==set(requests)
    candidates={}
    for row in rows:
        request=requests[row['ordinal']];code=request['nativeSHA256']
        assert 'error' not in row and row['native']['matched'] and row['native']['reproducedSHA256']==code
        assert row['recipe']==request['recipe']
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in row['variants'])
        if code in candidates:assert [v['sha256'] for v in candidates[code]]==[v['sha256'] for v in row['variants']]
        candidates[code]=row['variants']
    job['comparisonPrograms']=[]
    for program in job['programs']:
        code=program['original']['sha256'];variants=candidates[code]
        assert program['cameras'][0]['sha256']==variants[0]['sha256'],code
        program['cameras']=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in variants]
        program['probeRasterPhase']=program['stage']==1
    assert len(job['programs'])==97
    job['connectedRasterPhase']=True
    assert job['width']%4==2, 'fixed odd-eye-width specialization'
    tree={}
    for folder in (Path(bank['nativeSource']),OVERLAY):
        for p in folder.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):tree[p.relative_to(folder).as_posix()]=p
    blob=b''
    for name,p in sorted(tree.items()):
        encoded=name.encode();blob+=struct.pack('<I',len(encoded))+encoded+bytes.fromhex(sha(p))
    job['sourceTree']=hashlib.sha256(blob).hexdigest()
    job['referenceDefinition']='native draw at the same logical per-eye resolution'
    job['candidateDefinition']='connected depth and color on matched raster phase; padded outputs persist across draws'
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
    sources=installed_sources()
    changed={'AFWCompactDepthStream.h','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactDepthChainTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for program in job['programs']+job['comparisonPrograms']:
        for code in [program['original'],*program['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','passive','depth-chain'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):
                assert r['connectedColorSequenceTested'] and r['colorSequenceFrames']==1
                assert r['declarationOnlyBindingsTested'] and r['failedCommandEvidenceTested'] and r['decodedUNormComparisonTested'] and r['rasterPhaseProbeTested'] and r['rasterPhaseDerivativeNegativeControl'] and r['rasterPhaseMRTAndStencilTested']
                assert r['rasterPhaseManifestTested'] and r['connectedRasterPhaseTested'] and r['persistentPhaseStorageTested']
            if prefix=='depth-chain':assert r['phaseAlignedDepthColorTested'] and r['phaseConnected']['changedPixels']==0 and r['phaseMixed']['changedPixels']>0 and r['persistentPhaseDepthColorTested'] and r['persistentPhaseConnected']['changedPixels']==0
            if prefix=='passive':assert r['pixelsUnchanged']==663 and r['menuCycleTriggerTested']
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactRasterPhaseStore.h'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);source_files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst)
        source_files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json')]
    assets += [Path(c['path']) for p in job['programs'] for c in p['cameras']]
    assets += [p for p in OVERLAY.rglob('*') if p.is_file()]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=source_files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(sources),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))


def configure():
    mixed.BASE=BASE;census.VERSION=167;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        connectedColorTargets=TARGETS,connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V167 connected raster phase armed; no game launch.')


def collect():
    # Reuse the same reports, including explicit rejection of partial capture.
    color.BASE=BASE;color.configure=configure;color.collect()
    path=BASE/'scene-report.json';report=read(path)
    report['comparisonDefinitions']={
        'eyes':'connected phase-aligned depth and color, compared with native draw',
        'colorSequenceResults':'all six connected scene outputs with the same raster phase'}
    report['connectedRasterPhase']=True
    census.write(path,report)


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('compile','prepare','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
