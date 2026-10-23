"""V188: owned previous-frame alpha history for the compact reflection chain."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import afw_compact_reflection_sampling as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v188-alpha-history'
PRIOR = previous.BASE
reflection = previous.previous
trace = previous.trace
read, write = previous.read, previous.write


def analyze():
    BASE.mkdir(exist_ok=True)
    old = read(PRIOR/'reflection-chain-report.json')
    assert len(old['runs']) == 1
    frames = old['runs'][0]['frames']
    assert len(frames) == 2
    evidence = []
    for frame in frames:
        report = frame['streamReport']
        assert frame['complete'] and frame['expectedOrder']
        assert not report['failures'] and not report['allocationFailure'] and report['mainValid']
        stages = []
        for s in frame['stages']:
            stages.append(dict(stage=s.get('pass', s.get('kernel')),
                nativeSeeds=s.get('nativeSeedInputs', s.get('nativeSeedTargets')),
                comparisons=[dict(eye=r['eye'], changedPixels=r['comparison']['changedPixels'],
                    linearHDRDifference=r['comparison'].get('linearHDRDifference')) for r in s['results']]))
        normal = frame['stages'][0]['reflectionContract']
        assert normal['sampling'][0]['address'] == [4, 4, 4]
        assert normal['sampling'][0]['boundaryAdjusted']
        ssr = next(s for s in frame['stages'] if s.get('pass') == 'ssr_raytrace')
        assert len(ssr['nativeSeedInputs']) == 1 and ssr['nativeSeedInputs'][0]['target'] == 3
        evidence.append(dict(frame=frame['frame'], stages=stages, normalContract=normal,
            stream={k:report[k] for k in ('draws', 'fullscreenDraws', 'connectedComputeDispatches',
                'nativeColorInputSeeds', 'residentImages', 'peakBytesPerEye', 'bytesPerEye')}))
    run = Path(old['runs'][0]['path']).parent
    states, resources, slots, alpha, alpha_reads = {}, {}, {}, [], []
    known = {p['original']['sha256'] for p in read(PRIOR/'scene-job.json')['programs']}
    wanted = {f['frame'] for f in frames}
    summary = None
    for line in (run/'execution.jsonl').open():
        r = json.loads(line)
        if r['event'] == 'state': states[r['id']] = r
        if r['event'] == 'resource': resources[r['id']] = r
        if r['event'] == 'native_targets': slots = {(s['kind'], s['target']):s['resource'] for s in r['slots']}
        if r['event'] == 'summary': summary = r
        if r.get('frame') not in wanted or (0, 3) not in slots: continue
        target = slots[(0, 3)]
        if r['event'] == 'resource_operation' and ((r.get('view') or {}).get('resource') == target or r.get('destination') == target):
            alpha.append(r)
        if r['event'] == 'command':
            s = states[r['state']]
            if reflection.RASTER.get((s.get('ps') or {}).get('sha256')) == 'ssr_raytrace':
                descriptor = resources[target]
                assert (descriptor['width'], descriptor['height'], descriptor['format']) == (7294, 3647, 26)
                alpha_reads.append(dict(frame=r['frame'], order=r['order'], resource=target))
            if any(o and o.get('resource') == target for o in s.get('outputs', [])):
                ps = (s.get('ps') or {}).get('sha256')
                alpha.append(dict(event='alpha_draw', frame=r['frame'], order=r.get('order'), ps=ps, known=ps in known))
    assert summary and summary['reason'] == 'complete' and not summary['failed']
    assert alpha and all(r.get('known', True) for r in alpha)
    assert len(alpha_reads) == 2
    for read_event in alpha_reads:
        ops = [r for r in alpha if r['frame'] == read_event['frame']]
        clears = [r for r in ops if r['event'] == 'resource_operation']
        assert len(clears) == 1 and clears[0]['operation'] == 'ClearRenderTargetView'
        assert clears[0]['values'] == [0, 0, 0, 0] and read_event['order'] < clears[0]['order']
        assert all(r['order'] > clears[0]['order'] for r in ops if r['event'] == 'alpha_draw')
    result = dict(summary=summary, frames=evidence, alphaOperations=alpha, alphaReads=alpha_reads,
        conclusion='Both reflection chains completed. The normal sampler uses BORDER addressing; the scoped clamp corrects the V186 contract rejection. Previous alpha remains the only native SSR seed.',
        limitations='SSR and blur outputs matched in this scene, but nonzero reflection content is not established by that match. Whole-image HDR differences remain. No timing claim.',
        performanceMeasured=False)
    write(PRIOR/'interpretation.json', result)
    write(BASE/'v187-evidence.json', dict(capture=str(run/'execution.jsonl'), captureSHA256=sha(run/'execution.jsonl'), **result))


def prepare():
    BASE.mkdir(exist_ok=True)
    job = read(PRIOR/'scene-job.json')
    job['candidateDefinition'] = 'V188 compact reflection chain with owned alpha producers and previous-frame alpha history'
    job['connectedAlphaHistory'] = True
    job['connectedColorTargets'].append(3)
    assert len(job['connectedColorTargets']) == len(set(job['connectedColorTargets'])) == 10
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request'): shutil.copyfile(PRIOR/n, BASE/n)
    return job


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets'] + [3]
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 188; trace.census.ARTIFACT = BASE; trace.census.verify = verify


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
    changed = {'AFWCompactDepthStream.h', 'AFWCompactSceneTrial.h', 'AFWCompactReflectionTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in changed: assert sha(Path(item['path'])) == item['sha256'], item['path']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values(): assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert job['programs'] == old['programs'] and len(job['programs']) == 122
    assert (job['width'], job['height']) == (7294, 3647)
    assert job['connectedReflections'] and job['connectedAlphaHistory']
    assert job['connectedColorTargets'] == old['connectedColorTargets'] + [3]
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
    for name, h in read(BASE/'tested-binaries.json').items(): assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__), INPUT/'src/AFWCompactAlphaHistory.h'}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v187-evidence.json')]
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V188 verified: owned alpha history and inherited connected pipeline checks.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V188 armed; no game launch.')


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
            order = [r.get('pass', r.get('kernel')) for r in stages]
            frames.append(dict(frame=frame, stages=stages, streamReport=end, alphaHistoryCommits=commits,
                complete=len(stages) == 5 and all(r.get('success') and len(r.get('results', [])) == 2 for r in stages),
                expectedOrder=order == ['normal_downsample', 'ssr_raytrace', 'ssr_blur_h', 'ssr_blur_v', 'fog_reflections']))
        runs.append(dict(path=str(path), frames=frames))
    write(BASE/'alpha-history-report.json', dict(runs=runs, performanceMeasured=False))


def restore():
    configure(); trace.census.restore()


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('analyze', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[p.parse_args().action]()
