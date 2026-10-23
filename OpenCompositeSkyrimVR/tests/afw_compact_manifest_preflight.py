"""V180: repair material phase metadata and preflight the exact deployment."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_shadow_edges as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v180-manifest-preflight'
PRIOR=previous.BASE
trace=previous.previous
read=previous.read
write=previous.write


def prepare():
    BASE.mkdir(exist_ok=True)
    job=read(PRIOR/'scene-job.json');expected=set(read(PRIOR/'shader-change-proof.json')['addedPrograms'])
    changed=[]
    for program in job['programs']:
        if program['stage']==1 and not program.get('probeRasterPhase',False):
            h=program['original']['sha256'];assert h in expected
            program['probeRasterPhase']=True;changed.append(h)
    assert set(changed)==expected and len(changed)==4
    assert all(p.get('probeRasterPhase',False)==(p['stage']==1) for p in job['programs'])
    job['candidateDefinition']='V179 shaders with required raster-phase metadata for all four added pixel shaders; exact-manifest preflight'
    write(BASE/'scene-job.json',job)
    write(BASE/'manifest-repair.json',dict(changedPrograms=changed,changedField='probeRasterPhase',
        oldManifestSHA256=sha(PRIOR/'scene-job.json'),newManifestSHA256=sha(BASE/'scene-job.json'),
        shaderBytecodeUnchanged=True,runtimeUnchanged=True,resolutionUnchanged=True))
    for name in ('known-programs.json','capture.request'):
        shutil.copyfile(PRIOR/name,BASE/name)
    return job


def configure():
    trace.BASE=BASE;trace.PRIOR=PRIOR;trace.prepare=prepare;trace.configure=configure
    trace.color.TARGETS=trace.TARGETS;trace.mixed.BASE=BASE
    trace.census.VERSION=180;trace.census.ARTIFACT=BASE;trace.census.verify=verify


def tests():
    prepare()
    for device in ('hardware','warp'):
        subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactManifestTests.exe'),device,
            str(BASE/'scene-job.json'),str(PRIOR/'scene-job.json'),str(BASE/f'manifest-{device}.json')],check=True)


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployed=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployed and deployed['status']=='deployed':
        originals={x['path']:x for x in deployed['originals']}
        for item in prior['baseline']:
            path=Path(item['path']);old=originals.get(str(path))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(path)==deployed['candidateInputSHA256' if path.suffix=='.dll' else 'testIniSHA256']
            else:assert sha(path)==item['sha256']
        assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==trace.census.ORIGINAL_CS
    installed=installed_sources()
    assert sha(INPUT/'build/vs/Release/OpenCompositeInput.dll')==prior['candidateInputSHA256']
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name!='CMakeLists.txt':assert sha(Path(item['path']))==item['sha256'],item['path']
    reused={x['path']:x for x in prior['assets']+prior['reusedAssets']}
    for item in reused.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    before=read(PRIOR/'scene-job.json');before['candidateDefinition']=job['candidateDefinition']
    changed=set(read(BASE/'manifest-repair.json')['changedPrograms'])
    for program in before['programs']:
        if program['original']['sha256'] in changed:program['probeRasterPhase']=True
    assert before==job and len(job['programs'])==109 and (job['width'],job['height'])==(7294,3647)
    for program in job['programs']:
        for code in [program['original'],*program['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        path=BASE/f'manifest-{device}.json';r=read(path);reports.append(path)
        assert r['passed'] and r['debugWarnings']==0 and r['programs']==109 and r['createdShaders']==327
        assert r['productionTrialInitialized'] and r['productionCaptureInitialized']
        assert r['manifestSHA256']==sha(BASE/'scene-job.json') and r['controlSHA256']==sha(PRIOR/'scene-job.json')
        assert r['controlRejection']=='trial_raster_phase_bank' and r['nativeExtent']==[7294,3647]
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'tests/AFWCompactManifestTests.cpp'}
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);files=[]
    for path in sorted(paths):
        dst=folder/path.name;shutil.copyfile(path,dst);files.append(dict(path=str(path),snapshot=str(dst),sha256=sha(path)))
    assets=reports+[BASE/name for name in ('scene-job.json','manifest-repair.json','known-programs.json','capture.request')]
    binary=INPUT/'build/vs/Release/OCUAFWCompactManifestTests.exe'
    binary_snapshot=BASE/'tested-OCUAFWCompactManifestTests.exe'
    if binary_snapshot.exists():assert sha(binary_snapshot)==sha(binary)
    else:shutil.copyfile(binary,binary_snapshot)
    assets+=[binary_snapshot]
    write(BASE/'verification.json',dict(passed=True,sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],
        reusedAssets=list(reused.values()),baseline=prior['baseline'],installedSourcesUnchanged=len(installed),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),jobSHA256=sha(BASE/'scene-job.json'),
        freshValidationReports=2,reusedRenderingValidationReports=36,wholePipelineReady=False,performanceMeasured=False))
    print('V180 verified: exact production initialization and all 327 shader objects pass on hardware and WARP; V179 rejection reproduced.')


def deploy():
    configure();trace.census.deploy();receipt=read(BASE/'deployment.json')
    receipt['created'].append(str(trace.mixed.MARKER))
    receipt.update(offscreenCompactScene=True,captureTrigger=trace.settled.TRIGGER,nativeRasterCoordinates=True,
        connectedColorTargets=trace.TARGETS,connectedColorFrameLimit=2,traceColorDraws=True,traceColorFullResolution=True,
        exactManifestPreflight=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',receipt)
    shutil.copyfile(BASE/'scene-job.json',trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V180 armed; no game launch.')


def collect():
    configure()
    try:trace.collect()
    except StopIteration:
        # An initialization failure has no header/frames. Preserve the raw
        # capture and report it explicitly instead of hiding it in analysis.
        failures=[]
        for path in (BASE/'runtime').glob('*/execution.jsonl'):
            rows=[json.loads(line) for line in path.open()]
            if any(r['event']=='header' for r in rows):continue
            summary=next((r for r in rows if r['event']=='summary' and r.get('failed')),None)
            if summary:failures.append(dict(path=str(path),summary=summary))
        if not failures:raise
        write(BASE/'capture-failure.json',dict(passed=False,comparisonsAvailable=False,failures=failures))
        print('Capture failed before initialization; raw evidence saved in capture-failure.json.')


def restore():
    configure();trace.census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
