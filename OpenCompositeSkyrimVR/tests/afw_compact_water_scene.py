"""V192: cover every newly observed scene program before repeating the water comparison."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_water_materials as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v192-water-scene'
PRIOR = previous.BASE
reflection, trace = previous.reflection, previous.trace
read, write = previous.read, previous.write
CAPTURE = PRIOR/'runtime/109804-2137641171/execution.jsonl'
ADDED = {
    '1f443146b39c18891929fe1bd98e26ee531c1468351b963a23fce1aff1a6fe28',
    '3f49033226477381823d8ecc983241483cf92c96b3842b858492f0f70ff30f9c',
    '2f49a91ff6c304d28f58d16913426e7f191c54afaa0a95a5f95ed87eaabf49a2',
    'ac29271a9708cf5346c96d64f2153afb72b590ee4ba4fd9b753c71e88a2e5b8d',
    '43bcf7b6ad1c3a672c76c488ff42217e57dd8069df521b39d4b34e3e339e4d48',
    '85b4626031c1029e6b0a4ba652b57957fa0797bc18f4cf066b90041350ebe571',
    '42f2f2a92dfb9a2410686549196807831e1604fb500d497b525296e193614106',
    'dfac560f6fbfa02d4e07f9af58809f68a61f96204b43c86d6521fca7322e891d',
}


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
            # The eight additions all belong to stereo scene geometry.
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
        mask = d['waterInputs']['audit']['nativeWaterMask']
        assert mask['available'] and all(n > 0 for n in mask['activeTexels'])
        evidence.append(dict(frame=f['frame'], firstFailure=d['firstFailure'],
            failures=d['failures'], allocationFailure=d['allocationFailure'],
            nativeWaterMask=mask, replayedMaterials=d['waterMaterials']['draws']))
    job = read(PRIOR/'scene-job.json')
    known = {p['original']['sha256'] for p in job['programs']}
    observed_frames = observed(job)
    missing = set().union(*(set(f['programs']) - known for f in observed_frames.values()))
    assert missing == ADDED, missing
    result = dict(frames=evidence, addedPrograms=sorted(ADDED), capture=str(CAPTURE),
        captureSHA256=sha(CAPTURE), performanceMeasured=False,
        conclusion='Visible water exercised, but an unsupported depth VS invalidated the connected chain before water. No water correctness result. Add all eight missing scene variants together.')
    write(BASE/'v191-evidence.json', result)
    write(PRIOR/'interpretation.json', result)


def compile():
    analyze()
    shutil.copytree(PRIOR/'overlay', BASE/'overlay', dirs_exist_ok=True)
    # Preserve the exact V191 helpers; only the compiled permutation set changes.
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
    job['candidateDefinition'] = 'V192 water material comparison with all eight newly observed scene variants; unchanged V191 shader adapters and native headset output'
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request'):
        shutil.copyfile(PRIOR/n, BASE/n)
    return job


def coverage(job):
    known = {p['original']['sha256'] for p in job['programs']}
    result = []
    for frame, f in observed(job).items():
        missing = set(f['programs']) - known
        assert not missing, missing
        assert f['draws'] < 4096 and len(f['pairs']) < 128
        result.append(dict(frame=frame, stereoSceneDraws=f['draws'], uniquePairs=len(f['pairs']),
            missingPrograms=sorted(missing), addedOccurrences={h:n for h,n in f['programs'].items() if h in ADDED}))
    write(BASE/'observed-program-coverage.json', dict(passed=True, frames=result,
        captureSHA256=sha(CAPTURE), completeImageReplay=False,
        limitation='Program/layout/instance coverage only. GPU image and resource-provenance correctness still require the next capture.'))


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 192; trace.census.ARTIFACT = BASE; trace.census.verify = verify


def tests():
    coverage(prepare())
    previous.BASE = BASE
    previous.prepare = prepare
    previous.tests()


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
        assert sha(Path(item['snapshot'])) == sha(Path(item['path'])) == item['sha256']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values():
        assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert len(job['programs']) == 130 and job['programs'][:122] == old['programs']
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
            if prefix == 'manifest':
                assert r['programs'] == 130 and r['createdShaders'] == 390 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
    assert len(read(BASE/'sampling-negative-controls.json')) == 6
    for name, h in read(BASE/'tested-binaries.json').items():
        assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__)}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v191-evidence.json', 'observed-program-coverage.json', 'camera-job.json', 'camera-results.jsonl', 'overlay-manifest.json', 'sampling-negative-controls.json')]
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()] + list((BASE/'camera-bytecode').rglob('*.dxbc'))
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V192 verified: eight scene variants, complete observed geometry program coverage, unchanged rendering contracts.')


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
    print('V192 armed; no game launch.')


def collect():
    previous.BASE = BASE
    previous.configure = configure
    previous.collect()


def restore():
    configure(); trace.census.restore()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('analyze', 'compile', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[parser.parse_args().action]()
