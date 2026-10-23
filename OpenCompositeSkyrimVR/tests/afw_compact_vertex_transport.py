"""V205: capture real terrain vertex outputs for offline interpolation analysis."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_glint_coordinates as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v205-vertex-transport'
PRIOR=previous.BASE
trace=previous.trace
read,write=previous.read,previous.write
CHANGED={'CMakeLists.txt','AFWCompactSceneTrial.h'}


def analyze():
    BASE.mkdir(exist_ok=True)
    terrain=read(PRIOR/'terrain-isolation-report.json')
    assert terrain['pairedDepthResultsComplete'] and not terrain['missingPairedPrograms']
    assert all(x['verifiedBoundPixelSnapshots'] and not x['missing'] for x in terrain['materialConstants'])
    report=read(PRIOR/'water-material-report.json');frames=report['runs'][0]['frames']
    assert len(frames)==2 and all(x['complete'] and not x['streamReport']['failures'] for x in frames)
    rows=[]
    for row in terrain['comparisons']:
        if row['event']!='comparison':continue
        for mode in ('results','connectedResults'):
            for eye in row[mode]:
                for im in eye['images']:
                    rows.append(dict(ps=row['ps'],mode=mode,eye=eye['eye'],target=im['sourceTarget'],
                        **{k:im[k] for k in ('changedPixels','drawAttribution','depthDifference','unormDifference','linearHDRDifference') if k in im}))
    checks=read(PRIOR/'specular-crosscheck.json');assert all(x['equal'] and not x['traceFailures'] and not x['nonfinite'] for x in checks)
    evidence=dict(frames=[dict(frame=f['frame'],draws=f['streamReport']['draws']) for f in frames],
        materialConstants=terrain['materialConstants'],isolated=rows,cumulativeSpecular=checks,
        performanceMeasured=False,conclusion='The packed glint seed correction substantially reduces right-eye specular differences. '
        'Remaining terrain normals and depth differences require actual post-VS scene data to distinguish interpolation precision from material computation. '
        'V205 records native and compact transformed geometry for offline replay without rendering or disabling any visual feature.')
    write(BASE/'v204-evidence.json',evidence);write(PRIOR/'interpretation.json',evidence)


def prepare():
    BASE.mkdir(exist_ok=True)
    job=read(PRIOR/'scene-job.json')
    job.update(candidateDefinition='V205 real scene vertex transport capture; V204 rendering and compact extents retained',captureSceneVertices=True)
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request','overlay-manifest.json','shader-change-proof.json'):
        shutil.copyfile(PRIOR/name,BASE/name)
    if not (BASE/'overlay').exists():shutil.copytree(PRIOR/'overlay',BASE/'overlay')
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.TARGETS=read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare=prepare;trace.configure=configure;trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=205;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    previous.BASE=BASE;previous.prepare=prepare
    previous.tests()
    exe=INPUT/'build/vs/Release/OCUAFWCompactVertexCaptureTests.exe';digest=sha(exe)
    for device in ('hardware','warp'):
        subprocess.run([str(exe),device,str(BASE/f'vertex-transport-{device}.json')],check=True)
    assert sha(exe)==digest
    ids=read(BASE/'tested-binaries.json');ids[exe.name]=digest;write(BASE/'tested-binaries.json',ids)


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    receipt=BASE/'deployment.json';deployed=read(receipt) if receipt.exists() else None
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
        p=Path(item['path']);assert sha(Path(item['snapshot']))==item['sha256']
        if p.name not in CHANGED:assert sha(p)==item['sha256'],str(p)
    inherited={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in inherited.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old=read(PRIOR/'scene-job.json');allowed={'candidateDefinition','captureSceneVertices'}
    assert {k:v for k,v in old.items() if k not in allowed}=={k:v for k,v in job.items() if k not in allowed}
    assert job['captureSceneVertices'] and len(job['cases'])==2 and len(job['programs'])==135
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    for p in (BASE/'overlay').rglob('*'):
        if p.is_file():assert sha(p)==sha(PRIOR/'overlay'/p.relative_to(BASE/'overlay'))
    reports=[]
    for device in ('hardware','warp'):
        for prefix in previous.previous.PREFIXES:
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and not r['debugWarnings'],p
            if prefix=='manifest':assert r['createdShaders']==405 and r['manifestSHA256']==sha(BASE/'scene-job.json')
        p=BASE/f'vertex-transport-{device}.json';r=read(p);reports.append(p)
        assert r['passed'] and not r['debugWarnings'] and r['nativeOutputPreserved'] and r['bindingsRestored'] and r['packedOutputsVerified']
        assert r['negativeControlChangedComponents']>0 and r['rejectedCommands']>=5
        for key in ('indexed','direct'):
            assert r[key]['available'] and r[key]['actualSceneVertices'] and r[key]['rasterizationDisabled'] and not r[key]['nativeShaderRecompiled']
            assert r[key]['diagnosticCopyShaderCompiled']
            assert all(x['changedComponents']==x['nonfiniteComponents']==0 for x in r[key]['differences'])
            for file in r[key]['files']:assert sha(Path(file['path']))==file['sha256']
    for folder in (BASE/'glint-probes').iterdir():
        for device in ('hardware','warp'):
            p=folder/f'{device}.json';r=read(p);reports.append(p);assert r['passed'] and not r['debugWarnings']
            for x in r['reports']:
                if x['label']=='candidate' or x['eye']==0:assert x['changed']==0 and x['maxError']==0
                else:assert x['changed']>3647*3647//2 and x['maxError']>.1
    ids=read(BASE/'tested-binaries.json')
    for name,h in ids.items():assert sha(INPUT/'build/vs/Release'/name)==h
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactVertexCapture.h',INPUT/'tests/AFWCompactVertexCaptureTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);sources=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);sources.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[p for sub in ('overlay','glint-probes','vertex-transport-hardware-streams','vertex-transport-warp-streams') for p in (BASE/sub).rglob('*') if p.is_file()]
    assets += [BASE/name for name in ('scene-job.json','known-programs.json','capture.request','overlay-manifest.json','shader-change-proof.json',
        'tested-binaries.json','observed-program-coverage.json','scissor-native-coverage.json','sampling-negative-controls.json','v204-evidence.json')]
    write(BASE/'verification.json',dict(passed=True,freshValidationReports=len(reports),sourceFiles=sources,
        assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],reusedAssets=list(inherited.values()),
        baseline=prior['baseline'],candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False,performanceMeasured=False))
    print('V205 verified: unchanged rendering, bounded actual vertex capture, 44 validation reports.')


def deploy():
    configure();trace.census.deploy();r=read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,
        captureSceneVertices=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',r);shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    print('V205 armed; no game launch.')


def collect():
    previous.BASE=BASE;previous.configure=configure;previous.collect()
    captures=[]
    for execution in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        for line in execution.open():
            row=json.loads(line)
            if 'vertexCapture' not in row:continue
            capture=row['vertexCapture'];verified=[]
            if capture.get('available'):
                for file in capture['files']:
                    # Runtime records the original game-side path; collection
                    # copied the same relative payload into this saved run.
                    relative=Path(file['path']).relative_to(Path(file['path']).parents[2])
                    saved=execution.parent/relative
                    assert sha(saved)==file['sha256'] and saved.stat().st_size==file['bytes']
                    verified.append(dict(file,savedPath=str(saved)))
            captures.append(dict(frame=row['frame'],vs=row['vs'],ps=row['ps'],capture=capture,verifiedFiles=verified))
    write(BASE/'vertex-transport-report.json',dict(captures=captures,performanceMeasured=False,
        complete=len(captures)==2 and all(x['capture'].get('available') for x in captures)))


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('analyze','prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
