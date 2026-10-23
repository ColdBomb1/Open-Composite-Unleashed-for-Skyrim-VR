"""V190: compact refraction snapshots and water input coverage audit."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import afw_compact_exposure_history as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v190-water-inputs'
PRIOR = previous.BASE
reflection = previous.reflection
trace = previous.trace
read, write = previous.read, previous.write


def analyze():
    BASE.mkdir(exist_ok=True)
    report = read(PRIOR/'exposure-history-report.json')
    assert len(report['runs']) == 1
    run = report['runs'][0]; frames = run['frames']; assert len(frames) == 2
    evidence = []
    for index, f in enumerate(frames):
        d = f['streamReport']; assert f['complete'] and f['expectedOrder'] and f['finalAlphaCompared']
        assert not d['failures'] and not d['allocationFailure'] and d['mainValid']
        assert d['exposureHistoryImports'] == index and f['exposureHistoryCommits'][0]['success']
        adapt = f['adaptation'][0]
        assert len(adapt['nativeSeedInputs']) == 1-index
        domain = next(x for x in adapt['nativeSeedInputs']+adapt['connectedInputs'] if x['slot']==1)['domain']
        assert domain == ('initial_native_exposure_bootstrap' if index == 0 else 'previous_compact_exposure')
        def numeric(rows):
            return [dict(eye=x['eye'], changedPixels=x['comparison']['changedPixels'], hdr=x['comparison']['linearHDRDifference']) for x in rows]
        evidence.append(dict(frame=f['frame'], exposureDomain=domain, exposure=numeric(adapt['results']),
            finalAlpha=numeric(f['alphaHistoryCommits'][0]['results']), failures=d['failures']))
    path = Path(run['path']).with_name('execution.jsonl'); rows = [json.loads(l) for l in path.open()]
    states = {r['id']:r for r in rows if r['event']=='state'}
    resources = {r['id']:r for r in rows if r['event']=='resource'}
    slots = {s['resource']:(s['kind'],s['target']) for r in rows if r['event']=='native_targets' for s in r['slots']}
    water = []; wanted = {f['frame'] for f in frames}
    for frame in sorted(wanted):
        draws = [r for r in rows if r['event']=='command' and r['frame']==frame and
            any(slots.get(o.get('resource'))==(0,88) for o in states[r['state']].get('outputs',[]) if o)]
        ids = {next(b['view']['resource'] for b in states[r['state']]['ps']['bindings'] if b['type']==2 and b['slot']==1) for r in draws}
        assert len(ids)==1
        rid = ids.pop(); desc = resources[rid]
        assert (desc['width'],desc['height'],desc['format'],desc['bind']) == (7294,3647,26,8)
        copies = [r for r in rows if r['event']=='resource_operation' and r['frame']==frame and r.get('destination')==rid]
        assert len(copies)==1 and copies[0]['operation']=='CopyResource' and slots[copies[0]['source']]==(0,1)
        assert copies[0]['order'] < min(r['order'] for r in draws)
        water.append(dict(frame=frame, refractionResource=rid, descriptor=desc, copy=copies[0], materialDraws=len(draws),
            shaders=sorted({states[r['state']]['ps']['sha256'] for r in draws})))
    result = dict(frames=evidence, water=water, capture=str(path), captureSHA256=sha(path),
        conclusion='Exposure uses owned prior history in frame two. Final left alpha equals native; right alpha has sparse finite differences. Water refraction is a whole copy of main color before material draws.',
        limitations='Water rendering and its filtered coverage are not connected yet. Exposure and right-eye alpha differences remain tracked. No timing claim.', performanceMeasured=False)
    write(PRIOR/'interpretation.json', result); write(BASE/'v189-evidence.json', result)


def prepare():
    BASE.mkdir(exist_ok=True)
    job = read(PRIOR/'scene-job.json')
    job['candidateDefinition'] = 'V190 owned main-color refraction snapshots and water input audit'
    job['probeWaterInputs'] = True
    assert len(job['connectedColorTargets']) == len(set(job['connectedColorTargets'])) == 10
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request'): shutil.copyfile(PRIOR/n, BASE/n)
    return job


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 190; trace.census.ARTIFACT = BASE; trace.census.verify = verify


def tests():
    prepare()
    names = ['OpenCompositeInput.dll', 'OCUAFWCompactReflectionTests.exe', 'OCUAFWCompactManifestTests.exe',
        'OCUAFWCompactWaterInputTests.exe', 'OCUAFWCompactHDRTests.exe', 'OCUAFWCompactVolumetricTests.exe', 'OCUAFWCompactPostChainTests.exe',
        'OCUAFWCompactSceneTrialTests.exe', 'OCUAFWCompactDepthChainTests.exe', 'OCUAFWCompactComputeChainTests.exe']
    ids = {n:sha(INPUT/'build/vs/Release'/n) for n in names}
    for device in ('hardware', 'warp'):
        jobs = [('OCUAFWCompactWaterInputTests.exe', [BASE/f'water-inputs-{device}.json']),
            ('OCUAFWCompactReflectionTests.exe', [BASE/'scene-job.json', BASE/f'reflections-{device}.json']),
            ('OCUAFWCompactManifestTests.exe', [BASE/'scene-job.json', reflection.SHADOW/'scene-job.json', BASE/f'manifest-{device}.json']),
            ('OCUAFWCompactHDRTests.exe', [BASE/'scene-job.json', BASE/f'bloom-chain-{device}.json']),
            ('OCUAFWCompactVolumetricTests.exe', [BASE/'scene-job.json', BASE/f'volumetric-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe', [BASE.parent/'v184-hdr-chain/scene-job.json', BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe', [BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe', [BASE/f'scene-r32-{device}.json', 'r32']),
            ('OCUAFWCompactDepthChainTests.exe', [BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe', [BASE/f'compute-chain-{device}.json', reflection.NATIVE,
                reflection.BASE/'overlay', BASE.parent/'v167-connected-raster-phase/overlay'])]
        for exe, args in jobs:
            subprocess.run([str(INPUT/'build/vs/Release'/exe), device, *map(str, args)], check=True)
    assert ids == {n:sha(INPUT/'build/vs/Release'/n) for n in names}
    write(BASE/'tested-binaries.json', ids)


def verify():
    job = prepare(); prior = read(PRIOR/'verification.json')
    deployment = read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status'] == 'deployed':
        originals = {x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p = Path(item['path']); old = originals.get(str(p))
            if old:
                assert sha(Path(old['backup'])) == old['sha256'] == item['sha256']
                assert sha(p) == deployment['candidateInputSHA256' if p.suffix == '.dll' else 'testIniSHA256']
            else: assert sha(p) == item['sha256']
        assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    else: baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == trace.census.ORIGINAL_CS
    installed = installed_sources()
    changed = {'AFWCompactDepthStream.h', 'AFWCompactSceneTrial.h', 'AFWCompactSceneInputs.h', 'CMakeLists.txt'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in changed: assert sha(Path(item['path'])) == item['sha256'], item['path']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values(): assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert job['programs'] == old['programs'] and len(job['programs']) == 122
    assert (job['width'], job['height']) == (7294, 3647)
    assert job['connectedReflections'] and job['connectedAlphaHistory'] and job['connectedExposureHistory'] and job['probeWaterInputs']
    assert job['connectedColorTargets'] == old['connectedColorTargets']
    for p in job['programs']:
        for code in [p['original'], *p['cameras']]: assert sha(Path(code['path'])) == code['sha256']
    reports = []
    for device in ('hardware', 'warp'):
        for prefix in ('water-inputs', 'reflections', 'manifest', 'bloom-chain', 'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain'):
            path = BASE/f'{prefix}-{device}.json'; r = read(path); reports.append(path)
            assert r['passed'] and r['debugWarnings'] == 0
            if prefix == 'water-inputs':
                assert len(r['cases']) == 2 and r['negativeCases'] >= 44 and r['nativeInputsPoisoned'] and r['copyMomentVerified']
            if prefix == 'manifest':
                assert r['programs'] == 122 and r['createdShaders'] == 366 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
            if prefix == 'reflections':
                assert r['samplerCases'] == 64 and r['negativeCases'] >= 66 and r['alphaHistoryCases'] == 4
                assert r['independentNativeOracle'] and r['nativeInputsPoisoned']
            if prefix == 'bloom-chain':
                assert r['exposureHistoryCases'] == 4 and r['negativeCases'] >= 116 and r['nativeIntermediatePoisoned']
    for name, h in read(BASE/'tested-binaries.json').items(): assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__), INPUT/'src/AFWCompactWaterInputs.h', INPUT/'tests/AFWCompactWaterInputTests.cpp', INPUT/'CMakeLists.txt'}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v189-evidence.json')]
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V190 verified: compact refraction producer, water input audit, and inherited pipeline checks.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedExposureHistory=True, probeWaterInputs=True, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V190 armed; no game launch.')


def collect():
    configure(); trace.collect(); runs = []
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows = [json.loads(l) for l in path.open()]; frames = []
        for row in rows:
            if row['event'] != 'depth_stream_end' or not row['report']['waterInputs']['materialDraws']: continue
            d = row['report']; water = d['waterInputs']
            frames.append(dict(frame=row['frame'], waterInputs=water, streamReport=d,
                complete=not d['failures'] and not d['allocationFailure'] and d['mainValid'] and not water['failed'] and water['copies']>0 and water['materialDraws']==water['readyMaterialDraws'] and
                    water['audit'] is not None and all(x['available'] for x in water['audit']['refraction']) and water['audit']['nativeWaterMask']['available']))
        runs.append(dict(path=str(path), frames=frames))
    write(BASE/'water-input-report.json', dict(runs=runs, performanceMeasured=False))


def restore():
    configure(); trace.census.restore()


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('analyze', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[p.parse_args().action]()
