"""V189: owned exposure history across the compact HDR and bloom chain."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import afw_compact_alpha_history as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v189-exposure-history'
PRIOR = previous.BASE
reflection = previous.reflection
trace = previous.trace
read, write = previous.read, previous.write


def analyze():
    BASE.mkdir(exist_ok=True)
    old = read(PRIOR/'alpha-history-report.json')
    assert len(old['runs']) == 1
    frames = old['runs'][0]['frames']; assert len(frames) == 2
    evidence = []
    for index, f in enumerate(frames):
        d = f['streamReport']
        assert f['complete'] and f['expectedOrder'] and not d['failures'] and not d['allocationFailure']
        assert len(f['alphaHistoryCommits']) == 1 and f['alphaHistoryCommits'][0]['success']
        assert d['alphaHistoryImports'] == index and d['alphaCurrentClearObserved']
        assert any(t['target'] == 3 and t['valid'] and t['draws'] > 0 for t in d['retainedColors'])
        ssr = next(s for s in f['stages'] if s.get('pass') == 'ssr_raytrace')
        assert len(ssr['nativeSeedInputs']) == 1-index
        history = next(i for i in ssr['nativeSeedInputs'] + ssr['connectedInputs'] if i['target'] == 3)
        assert history['domain'] == ('initial_native_alpha_bootstrap' if index == 0 else 'previous_compact_alpha')
        remaining = [s for s in d['postEvents'] if s.get('nativeSeedInputs')]
        evidence.append(dict(frame=f['frame'], alphaHistory=history, alphaCommit=f['alphaHistoryCommits'][0],
            remainingNativeInputs=[dict(stage=s['pass'], inputs=s['nativeSeedInputs']) for s in remaining],
            stream={k:d[k] for k in ('draws','residentImages','peakBytesPerEye','bytesPerEye','retainedColors')}))
    run = Path(old['runs'][0]['path']).parent
    states, slots, resources, exposure, water = {}, {}, {}, [], []
    wanted = {f['frame'] for f in frames}; summary = None
    for line in (run/'execution.jsonl').open():
        r = json.loads(line)
        if r['event'] == 'state': states[r['id']] = r
        if r['event'] == 'resource': resources[r['id']] = r
        if r['event'] == 'native_targets': slots = {s['resource']:(s['kind'],s['target']) for s in r['slots']}
        if r['event'] == 'summary': summary = r
        if r.get('frame') not in wanted: continue
        if r['event'] == 'resource_operation':
            target = slots.get((r.get('view') or {}).get('resource',r.get('destination')))
            if target in [(0,88),(0,89),(0,90)]: water.append(r)
        if r['event'] != 'command': continue
        s = states[r['state']]; ps = s.get('ps') or {}
        outputs = [slots.get(o.get('resource')) for o in s.get('outputs',[]) if o]
        if ps.get('sha256') == '0044c044b54907019fd94087444018f0200f92ae8959a9c8e8b7d6eee4dc8aef':
            b = next(b for b in ps['bindings'] if b['type']==2 and b['slot']==1)
            rid = b['view']['resource']; desc = resources[rid]
            assert (desc['width'],desc['height'],desc['format']) == (2,2,26)
            assert slots[rid] in [(0,31),(0,33)] and outputs[0] in [(0,31),(0,33)] and outputs[0] != slots[rid]
            exposure.append(dict(frame=r['frame'],order=r['order'],source=slots[rid],output=outputs[0],resource=rid))
        if any(o in [(0,88),(0,89),(0,90)] for o in outputs):
            water.append(dict(event='water_draw',frame=r['frame'],order=r['order'],outputs=outputs,ps=ps.get('sha256')))
    assert len(exposure)==2 and exposure[1]['source']==exposure[0]['output']
    assert summary and summary['reason']=='complete' and not summary['failed']
    result = dict(summary=summary, frames=evidence, exposure=exposure, water=water,
        conclusion='Both frames produce valid compact alpha; the second reflection chain consumes that history without native alpha. HDR exposure alternates exact 2x2 targets31/33.',
        limitations='Water color88 has no observed clear and requires mask/coverage-aware provenance; water history is cleared then partially overwritten. Numerical image differences remain. No performance claim.',
        alphaComparisonNote='The color_sequence sample precedes alpha production, so alpha3 comparisons there are unavailable. V189 adds alpha_history_commit.results at frame end; V188 establishes owned provenance, not numeric alpha equality.',
        waterSourceReview=dict(path=str(reflection.BASE/'overlay/ISWaterBlend.hlsl'),
            sha256=sha(reflection.BASE/'overlay/ISWaterBlend.hlsl'), currentColorTarget=88, historyTargets=[89,90],
            coverageMask='normal4 or5 .z; discard below 1e-4',
            historyWrite='premultiplied color plus coverage into freshly cleared alternate target',
            remainingWork='Validate owned color coverage only where sampled; connect reduced SSR inputs used by Water.hlsl before enabling owned water color. Do not assume whole-image overwrite.'),
        performanceMeasured=False)
    write(PRIOR/'interpretation.json',result)
    write(BASE/'v188-evidence.json',dict(capture=str(run/'execution.jsonl'),captureSHA256=sha(run/'execution.jsonl'),**result))


def prepare():
    BASE.mkdir(exist_ok=True)
    job = read(PRIOR/'scene-job.json')
    job['candidateDefinition'] = 'V189 compact HDR adaptation consumes owned exposure history across frames'
    job['connectedExposureHistory'] = True
    assert len(job['connectedColorTargets']) == len(set(job['connectedColorTargets'])) == 10
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request'): shutil.copyfile(PRIOR/n, BASE/n)
    return job


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 189; trace.census.ARTIFACT = BASE; trace.census.verify = verify


def tests():
    prepare()
    names = ['OpenCompositeInput.dll', 'OCUAFWCompactReflectionTests.exe', 'OCUAFWCompactManifestTests.exe',
        'OCUAFWCompactHDRTests.exe', 'OCUAFWCompactVolumetricTests.exe', 'OCUAFWCompactPostChainTests.exe',
        'OCUAFWCompactSceneTrialTests.exe', 'OCUAFWCompactDepthChainTests.exe', 'OCUAFWCompactComputeChainTests.exe']
    ids = {n:sha(INPUT/'build/vs/Release'/n) for n in names}
    for device in ('hardware', 'warp'):
        jobs = [('OCUAFWCompactReflectionTests.exe', [BASE/'scene-job.json', BASE/f'reflections-{device}.json']),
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
    changed = {'AFWCompactDepthStream.h', 'AFWCompactSceneTrial.h', 'AFWCompactHDRTests.cpp', 'AFWCompactReflectionTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in changed: assert sha(Path(item['path'])) == item['sha256'], item['path']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values(): assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert job['programs'] == old['programs'] and len(job['programs']) == 122
    assert (job['width'], job['height']) == (7294, 3647)
    assert job['connectedReflections'] and job['connectedAlphaHistory'] and job['connectedExposureHistory']
    assert job['connectedColorTargets'] == old['connectedColorTargets']
    for p in job['programs']:
        for code in [p['original'], *p['cameras']]: assert sha(Path(code['path'])) == code['sha256']
    reports = []
    for device in ('hardware', 'warp'):
        for prefix in ('reflections', 'manifest', 'bloom-chain', 'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain'):
            path = BASE/f'{prefix}-{device}.json'; r = read(path); reports.append(path)
            assert r['passed'] and r['debugWarnings'] == 0
            if prefix == 'manifest':
                assert r['programs'] == 122 and r['createdShaders'] == 366 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
            if prefix == 'reflections':
                assert r['samplerCases'] == 64 and r['negativeCases'] >= 66 and r['alphaHistoryCases'] == 4
                assert r['independentNativeOracle'] and r['nativeInputsPoisoned']
            if prefix == 'bloom-chain':
                assert r['exposureHistoryCases'] == 4 and r['negativeCases'] >= 116 and r['nativeIntermediatePoisoned']
    for name, h in read(BASE/'tested-binaries.json').items(): assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__), INPUT/'src/AFWCompactExposureHistory.h'}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v188-evidence.json')]
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V189 verified: owned exposure history and inherited connected pipeline checks.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedExposureHistory=True, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V189 armed; no game launch.')


def collect():
    configure(); trace.collect(); runs = []
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows = [json.loads(l) for l in path.open()]; frames = []
        for frame in sorted({r['frame'] for r in rows if r.get('phase') == 3}):
            stages = [r for r in rows if r.get('frame') == frame and
                ((r['event'] == 'connected_post' and r['pass'] in reflection.RASTER.values()) or
                 (r['event'] == 'connected_compute' and r['kernel'] in reflection.COMPUTE.values()))]
            end = next((r['report'] for r in rows if r.get('frame') == frame and r['event'] == 'depth_stream_end'), {})
            commits = [r for r in rows if r.get('frame') == frame and r['event'] == 'alpha_history_commit']
            exposures = [r for r in rows if r.get('frame') == frame and r['event'] == 'exposure_history_commit']
            adaptation = [r for r in rows if r.get('frame') == frame and r['event'] == 'connected_post' and r.get('pass') == 'hdr_adapt']
            order = [r.get('pass', r.get('kernel')) for r in stages]
            exposure_complete = len(adaptation) == 1 and adaptation[0].get('success') and len(adaptation[0].get('results', [])) == 2 and len(exposures) == 1 and exposures[0].get('success')
            alpha_compared = len(commits) == 1 and len(commits[0].get('results', [])) == 2 and all(r.get('available') for r in commits[0]['results'])
            frames.append(dict(frame=frame, stages=stages, streamReport=end, alphaHistoryCommits=commits, exposureHistoryCommits=exposures, adaptation=adaptation,
                exposureComplete=bool(exposure_complete), finalAlphaCompared=bool(alpha_compared),
                complete=bool(exposure_complete) and len(stages) == 5 and all(r.get('success') and len(r.get('results', [])) == 2 for r in stages),
                expectedOrder=order == ['normal_downsample', 'ssr_raytrace', 'ssr_blur_h', 'ssr_blur_v', 'fog_reflections']))
        runs.append(dict(path=str(path), frames=frames))
    write(BASE/'exposure-history-report.json', dict(runs=runs, performanceMeasured=False))


def restore():
    configure(); trace.census.restore()


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('analyze', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[p.parse_args().action]()
