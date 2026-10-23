"""V194: RGB water overwrite semantics and the remaining observed lighting variant."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_scissor_domain as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v194-water-overwrite'
PRIOR = previous.BASE
reflection, trace = previous.reflection, previous.trace
read, write = previous.read, previous.write
CAPTURE = PRIOR/'runtime/140660-2143516125/execution.jsonl'
ADDED = {'faa1f7a364499c4acd9ddf4dfdab283f65bbd3a28a3becbafeff7c13fd33beb2'}

# This pair only writes unretained target18 before the first V193 failure.
# Binding the main depth image does not make a draw a depth writer.
EXCLUDED = {
    '1168fdccf1f19f4fa8877ce509d11b47bc1e08b16fb4e666c2c449f3dfb88da3',
    'd373b8d7d3bdc78b9faf42b4f89efb3ac2a17203f7d8c7931a3517b20913be9d',
}
CHANGED = {'AFWCompactDepthStream.h', 'AFWCompactWaterInputTests.cpp'}
NEW_SOURCES = [INPUT/'src/AFWCompactWaterOutput.h', INPUT/'tests/AFWWaterOutputFixture.h']
legacy = previous.legacy



def observed(job):
    """Program coverage only: this does not claim to replay captured texture contents."""
    targets = {(0, t) for t in job['connectedColorTargets']} | {(0, 88), (1, 0)}
    states, slots, frames = {}, {}, {}
    for line in CAPTURE.open():
        r = json.loads(line)
        if r['event'] == 'state':
            states[r['id']] = r
        elif r['event'] == 'native_targets':
            slots.update({s['resource']: (s['kind'], s['target']) for s in r['slots']})
        elif r['event'] == 'command' and r['phase'] == 3:
            s = states[r['state']]
            views = s.get('outputs', []) + [s.get('depth')]
            if not any(v and slots.get(v['resource']) in targets for v in views):
                continue
            # Non-instanced full-screen work has separate native-pass contracts.
            # Only stereo scene geometry is covered by this manifest scan.
            if r['kind'] not in (2, 3):
                continue
            f = frames.setdefault(r['frame'], dict(draws=0, programs=Counter(), pairs=set()))
            f['draws'] += 1
            pair = []
            for stage in ('vs', 'ps'):
                program = s.get(stage)
                h = program['sha256'] if program else None
                pair.append(h)
                if h:
                    f['programs'][h] += 1
            f['pairs'].add(tuple(pair))
            if set(pair) & EXCLUDED:
                assert set(pair) == EXCLUDED
                assert {slots.get(o['resource']) for o in s['outputs'] if o} == {(0,18)}
                assert slots.get(s['depth']['resource']) == (1,0)
                assert (r['frame'],r['ordinal']) in ((1828,11453),(1829,15422))
            if any(h in ADDED for h in pair):
                assert r['instances'] == 2 and r['firstInstance'] == 0
                assert not any(s.get(stage) for stage in ('gs', 'hs', 'ds'))
                assert not any(s['unobservedExtraStages'])
                assert s['inputAssembler']['layoutAvailable']
    assert len(frames) == 2
    return frames


def analyze():
    BASE.mkdir(exist_ok=True)
    report = read(PRIOR/'water-material-report.json')
    assert len(report['runs']) == 1 and len(report['runs'][0]['frames']) == 2
    evidence = []
    for f in report['runs'][0]['frames']:
        d = f['streamReport']
        assert not f['complete'] and d['firstFailure']['reason'] == 'depth_program_unknown'
        assert d['firstFailure']['ps'] in ADDED
        assert not d['allocationFailure'] and 'depth_begin' not in d['failures']
        assert d['failures']['water_material_blend'] == 1
        evidence.append(dict(frame=f['frame'], firstFailure=d['firstFailure'], failures=d['failures'],
            successfulSceneDraws=d['draws'], allocationFailure=d['allocationFailure'],
            nativeWaterMask=d['waterInputs']['audit']['nativeWaterMask'],
            waterOutput=d['waterMaterials']))
    job = read(PRIOR/'scene-job.json')
    known = {p['original']['sha256'] for p in job['programs']}
    frames = observed(job)
    missing = set().union(*(set(f['programs']) - known for f in frames.values()))
    assert missing == ADDED | EXCLUDED, missing
    result = dict(frames=evidence, addedPrograms=sorted(ADDED), excludedUnretainedPair=sorted(EXCLUDED),
        capture=str(CAPTURE), captureSHA256=sha(CAPTURE),
        conclusion='The scissor failure is absent. One lighting PS is newly observed; water independently rejects its output-merger state. Add that PS and validate RGB-only overwrites with live-state diagnostics. No water correctness or performance conclusion.',
        outputMergerStateInOldCapture='not recorded', performanceMeasured=False)
    write(BASE/'v193-evidence.json', result); write(PRIOR/'interpretation.json', result)


def compile():
    analyze()
    shutil.copytree(PRIOR/'overlay', BASE/'overlay', dirs_exist_ok=True)
    # Preserve the exact water coordinate helpers; only this lighting permutation is added.
    shutil.copyfile(PRIOR/'overlay-manifest.json', BASE/'overlay-manifest.json')
    job = read(PRIOR/'camera-job.json')
    catalog = read(reflection.CATALOG/'all-replay-job.json')
    job['requests'] = []
    for h in sorted(ADDED):
        r = next(r for r in catalog['requests'] if r['nativeSHA256'] == h)
        r['nativeBytecodeFile'] = str(reflection.CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc')
        assert sha(Path(r['nativeBytecodeFile'])) == h
        job['requests'].append(r)
    job['bytecodeOutput'] = str(BASE/'camera-bytecode')
    write(BASE/'camera-job.json', job)
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'), str(reflection.NATIVE),
        str(BASE/'overlay'), str(BASE/'camera-job.json'), str(BASE/'overlay-manifest.json'),
        str(BASE/'camera-results.jsonl')], check=True)


def prepare():
    job = read(PRIOR/'scene-job.json')
    rows = [json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows) == len(ADDED)
    assert {r['native']['reproducedSHA256'] for r in rows} == ADDED
    for r in rows:
        h = r['native']['reproducedSHA256']
        assert r['native']['matched'] and 'error' not in r
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile'])) == v['sha256'] for v in r['variants'])
        assert [v['eye'] for v in r['variants']] == [0, 1]
        vertex = r['recipe']['profile'] == 'vs_5_0'
        p = dict(original=dict(path=str(reflection.CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc'), sha256=h),
            cameras=[dict(path=v['bytecodeFile'], sha256=v['sha256']) for v in r['variants']],
            stage=0 if vertex else 1,
            recipe=hashlib.sha256(json.dumps(r['recipe'], sort_keys=True, separators=(',', ':')).encode()).hexdigest(),
            probeRasterPhase=not vertex)
        if vertex:
            p['nativeRasterCoordinates'] = True
        job['programs'].append(p)
    job['candidateDefinition'] = 'V194 complete RGB-only water writes and remaining observed lighting PS; offscreen water comparison with native headset output'
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request'):
        shutil.copyfile(PRIOR/n, BASE/n)
    return job


def coverage(job):
    known = {p['original']['sha256'] for p in job['programs']}
    result = []
    for frame, f in observed(job).items():
        missing = set(f['programs']) - known - EXCLUDED
        assert not missing, missing
        assert f['draws'] < 4096 and len(f['pairs']) < 128
        result.append(dict(frame=frame, stereoSceneDraws=f['draws'], uniquePairs=len(f['pairs']),
            missingPrograms=sorted(missing), excludedUnretainedPrograms=sorted(set(f['programs']) & EXCLUDED), addedOccurrences={h:n for h,n in f['programs'].items() if h in ADDED}))
    write(BASE/'observed-program-coverage.json', dict(passed=True, frames=result,
        captureSHA256=sha(CAPTURE), completeImageReplay=False,
        limitation='Program/layout/instance coverage only. GPU image and resource-provenance correctness still require the next capture.'))


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 194; trace.census.ARTIFACT = BASE; trace.census.verify = verify


def tests():
    coverage(prepare())
    legacy.BASE = BASE
    legacy.prepare = prepare
    legacy.tests()
    checks = []
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32'):
            folder = BASE/f'{prefix}-{device}.json.assets'
            for path in sorted(folder.glob('scissor-*.jsonl')):
                rows = [json.loads(line) for line in path.open()]
                comparisons = [r for r in rows if r['event']=='comparison']
                assert len(comparisons)==1
                eyes = comparisons[0]['results']
                counts = [e['images'][0]['nativeDrawWork']['changedPixels'] for e in eyes]
                assert all(im['available'] and im['changedBytes']==0 for e in eyes for im in e['images'])
                name = path.stem.removeprefix('scissor-')
                if name=='active-left': assert counts[0]>0 and counts[1]==0
                if name=='active-right': assert counts[0]==0 and counts[1]>0
                if name in ('active-outside','active-empty'): assert counts==[0,0]
                if name.startswith('disabled'): assert all(n>0 for n in counts)
                checks.append(dict(device=device, format=prefix, case=name, nativeChangedPixels=counts,
                    pixelsEqual=True, trace=str(path), sha256=sha(path)))
    assert len(checks)==36
    write(BASE/'scissor-native-coverage.json', checks)


def verify():
    job = prepare(); coverage(job)
    prior = read(PRIOR/'verification.json')
    deployment = read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status'] == 'deployed':
        originals = {x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p = Path(item['path']); old = originals.get(str(p))
            if old:
                assert sha(Path(old['backup'])) == old['sha256'] == item['sha256']
                assert sha(p) == deployment['candidateInputSHA256' if p.suffix == '.dll' else 'testIniSHA256']
            else:
                assert sha(p) == item['sha256']
        assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    else:
        baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == trace.census.ORIGINAL_CS
    installed = installed_sources()
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in CHANGED:
            assert sha(Path(item['path'])) == item['sha256'], item['path']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values():
        assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert len(job['programs']) == 133 and job['programs'][:132] == old['programs']
    assert {k:v for k,v in job.items() if k not in ('programs','candidateDefinition')} == {k:v for k,v in old.items() if k not in ('programs','candidateDefinition')}
    assert (job['width'], job['height']) == (7294, 3647)
    for p in job['programs']:
        for code in [p['original'], *p['cameras']]:
            assert sha(Path(code['path'])) == code['sha256']
    for p in (BASE/'overlay').rglob('*'):
        if p.is_file():
            assert sha(p) == sha(PRIOR/'overlay'/p.relative_to(BASE/'overlay'))
    reports = []
    for device in ('hardware', 'warp'):
        for prefix in ('water-sampling', 'water-inputs', 'reflections', 'manifest', 'bloom-chain', 'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain'):
            path = BASE/f'{prefix}-{device}.json'; r = read(path); reports.append(path)
            assert r['passed'] and r['debugWarnings'] == 0
            if prefix in ('scene','scene-r32'):
                assert r['scissorCases'] == 9 and r['scissorPixelsMatchNative'] and r['scissorStateRestored']
            if prefix == 'water-inputs':
                o = r['outputMerger']
                assert o['passed'] and o['nanDestinationPoisoned'] and o['uncoveredPoisonPreserved']
                assert o['negativeCases'] == 13 and len(o['cases']) == 24
                assert all(c['comparison']['available'] and c['comparison']['changedBytes'] == 0 for c in o['cases'])
            if prefix == 'manifest':
                assert r['programs'] == 133 and r['createdShaders'] == 399 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
    assert len(read(BASE/'sampling-negative-controls.json')) == 6
    checks = read(BASE/'scissor-native-coverage.json')
    assert len(checks)==36
    for case in checks:
        assert sha(Path(case['trace']))==case['sha256'] and case['pixelsEqual']
    for name, h in read(BASE/'tested-binaries.json').items():
        assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__), *NEW_SOURCES}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v193-evidence.json', 'observed-program-coverage.json', 'camera-job.json', 'camera-results.jsonl', 'overlay-manifest.json', 'sampling-negative-controls.json')]
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [BASE/'scissor-native-coverage.json'] + [Path(x['trace']) for x in checks]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()] + list((BASE/'camera-bytecode').rglob('*.dxbc'))
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V194 verified: RGB overwrite oracle and complete observed lighting coverage; live water proof still required.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedExposureHistory=True, probeWaterInputs=True,
        probeWaterMaterials=True, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V194 armed; no game launch.')


def collect():
    legacy.BASE = BASE
    legacy.configure = configure
    legacy.collect()


def restore():
    configure(); trace.census.restore()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('analyze', 'compile', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[parser.parse_args().action]()
