"""V195: prove inactive material inputs before unbinding aliases of owned SSR."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import struct

import afw_compact_water_overwrite as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v195-material-inputs'
PRIOR = previous.BASE
reflection, trace = previous.reflection, previous.trace
read, write = previous.read, previous.write
CAPTURE = PRIOR/'runtime/109308-2163649890/execution.jsonl'
ADDED = set()

# This pair only writes unretained target18 before the first V193 failure.
# Binding the main depth image does not make a draw a depth writer.
EXCLUDED = {
    '1168fdccf1f19f4fa8877ce509d11b47bc1e08b16fb4e666c2c449f3dfb88da3',
    'd373b8d7d3bdc78b9faf42b4f89efb3ac2a17203f7d8c7931a3517b20913be9d',
}
CHANGED = {'AFWCompactDepthStream.h', 'CMakeLists.txt'}
NEW_SOURCES = [INPUT/'src/AFWCompactInactiveInputs.h', INPUT/'tests/AFWCompactInactiveInputTests.cpp']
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
    frames = report['runs'][0]['frames']
    assert len(report['runs']) == 1 and len(frames) == 2
    evidence = []
    for f in frames:
        d = f['streamReport']
        assert not f['complete'] and not d['allocationFailure']
        assert d['waterMaterials']['draws'] == 0 and d['waterMaterials']['failed']
        assert all(x['state']['overwritesRGB'] and x['state']['writeMask'] == 7 for x in d['waterMaterials']['outputStates'])
        evidence.append(dict(frame=f['frame'], firstFailure=d['firstFailure'], failures=d['failures'],
            successfulSceneDraws=d['draws'], waterInputs=d['waterInputs'], waterMaterials=d['waterMaterials']))
    assert evidence[0]['firstFailure']['reason'] == 'depth_input_ownership'
    assert evidence[1]['firstFailure']['reason'] == 'reflection_alpha_history_provenance'
    result = dict(frames=evidence, capture=str(CAPTURE), captureSHA256=sha(CAPTURE),
        conclusion='V194 RGB-only water overwrite accepted. First-frame material t6 aliases owned SSR109; trace executable liveness before removing the native binding. Second-frame alpha history failure follows incomplete first frame. Refraction right-eye differences remain unresolved; no water quality or performance pass.',
        performanceMeasured=False)
    write(BASE/'v194-evidence.json', result); write(PRIOR/'interpretation.json', result)
    source_review()





def prepare():
    BASE.mkdir(exist_ok=True)
    job = read(PRIOR/'scene-job.json')
    job['candidateDefinition'] = 'V195 current-draw inactive material input proof; offscreen water comparison with native headset output'
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request', 'overlay-manifest.json'):
        shutil.copyfile(PRIOR/n, BASE/n)
    shutil.copytree(PRIOR/'overlay', BASE/'overlay', dirs_exist_ok=True)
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
    trace.census.VERSION = 195; trace.census.ARTIFACT = BASE; trace.census.verify = verify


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
    inactive_tests()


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
    assert len(job['programs']) == 133 and job['programs'] == old['programs']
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
    for device in ('hardware','warp'):
        path = BASE/f'inactive-inputs-{device}.json'; r = read(path); reports.append(path)
        assert r['passed'] and r['debugWarnings'] == 0 and r['actualShaderContracts'] == 2
        assert r['bindingStateRestored'] and r['negativeCases'] == 16
        assert len(r['currentDrawCases']) == 20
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
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v194-evidence.json', 'observed-program-coverage.json', 'material-input-source-review.json', 'overlay-manifest.json', 'sampling-negative-controls.json')]
    assets += list((BASE/'shader-review').glob('*.asm'))
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [BASE/'scissor-native-coverage.json'] + [Path(x['trace']) for x in checks]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()] + list((BASE/'camera-bytecode').rglob('*.dxbc'))
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V195 verified: exact-program/current-draw inactive-input contracts; live water proof still required.')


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
    print('V195 armed; no game launch.')


def collect():
    legacy.BASE = BASE
    legacy.configure = configure
    legacy.collect()


def restore():
    configure(); trace.census.restore()


def source_review():
    from prepare_afw_native_ssr import disassemble, instructions
    folder = BASE/'shader-review'; folder.mkdir(exist_ok=True)
    shaders = []
    for p in read(PRIOR/'scene-job.json')['programs']:
        h = p['original']['sha256']
        if not h.startswith(('040d2824', 'dfac560f')):
            continue
        for label, obj in zip(('native','left','right'), [p['original'], *p['cameras']]):
            code = Path(obj['path']).read_bytes()
            assert hashlib.sha256(code).hexdigest() == obj['sha256']
            assembly = disassemble(code)
            path = folder/f'{h[:8]}-{label}.asm'; path.write_text(assembly)
            uses = [line for line in instructions(assembly) if ' t6.' in line or ' t6,' in line]
            assert len(uses) == (2 if h.startswith('040d') else 1), uses
            shaders.append(dict(program=h, variant=label, sha256=obj['sha256'], t6Instructions=uses,
                assembly=str(path), assemblySHA256=sha(path)))
    assert len(shaders) == 6
    paths = [PRIOR/'overlay/Water.hlsl', PRIOR/'overlay/Lighting.hlsl',
        reflection.NATIVE/'WaterEffects/WaterParallax.hlsli', reflection.NATIVE/'Common/Permutation.hlsli']
    # The instanced draw did not save FeatureData itself, but the immediately
    # preceding command did. Establish the same resource and absence of any
    # intervening write before decoding it; do not substitute a stale snapshot.
    states, mutations, samples = {}, {}, {}
    actual = None
    for line in CAPTURE.open():
        row = json.loads(line)
        if row['event'] == 'state':
            states[row['id']] = row
        if row['event'] == 'resource_operation' and row.get('destination'):
            if row['operation'] != 'Map' or row.get('mapType') != 1:
                mutations[row['destination']] = row['order']
        if row['event'] != 'command':
            continue
        for sample in row.get('constantSamples', []):
            if sample.get('cpuContents', {}).get('available'):
                samples[sample['resource']] = (sample, mutations.get(sample['resource']), row['ordinal'])
        if (row['frame'], row['ordinal']) != (1804, 12285):
            continue
        state = states[row['state']]
        assert state['ps']['sha256'].startswith('040d2824')
        cb = next(b for b in state['ps']['bindings'] if b['type'] == 0 and b['slot'] == 6)
        sample, mutation, ordinal = samples[cb['resource']]
        assert mutation == mutations.get(cb['resource'])
        blob = CAPTURE.parent/'cpu-constants'/f"{sample['cpuContents']['sha256']}.bin"
        assert sha(blob) == sample['cpuContents']['sha256']
        base = cb['firstConstant']*16
        data = blob.read_bytes()
        rain, enabled = struct.unpack_from('<f', data, base+420)[0], struct.unpack_from('<I', data, base+488)[0]
        assert rain == 0.0 and enabled == 0
        actual = dict(frame=row['frame'], command=row['ordinal'], sampledAt=ordinal,
            resource=cb['resource'], noInterveningWrite=True, lastMutation=mutation,
            raining=rain, enableRaindropFx=enabled, bytes=str(blob), sha256=sha(blob))
        break
    assert actual is not None
    write(BASE/'material-input-source-review.json', dict(shaders=shaders, actualFirstWaterDraw=actual,
        sources=[dict(path=str(p), sha256=sha(p)) for p in paths],
        review=[
            '040d2824 is FLOWMAP without BLEND_NORMALS. t6 contributes only to the ordinary parallaxOffset; base normals use separate flowmapParallaxOffset. The only surviving ordinary offset use is inside the wetterness rain-ripple branch. Raining <= 0 or EnableRaindropFx == 0 makes that result dead. Do not use zero normal amplitude as evidence.',
            'dfac560f has no TRUE_PBR. Its only t6 sample is controlled by ((PixelShaderDescriptor >> 24) & 63) == 2. Every other technique makes the sample inactive.',
            'Only the exact native and both reviewed camera bytecodes are admitted. Current bound CB ranges and CPU shadow bytes are checked at each aliased draw. Unavailable fields or active branches reject the compact draw. The shader source and settings are unchanged; a scoped null binding removes the native stereo dependency.'
        ], automaticFullDataflowProof=False, wholeMaterialPixelProof=False))


def inactive_tests():
    exe = INPUT/'build/vs/Release/OCUAFWCompactInactiveInputTests.exe'
    h = sha(exe)
    for device in ('hardware', 'warp'):
        subprocess.run([str(exe), device, str(BASE/'scene-job.json'), str(BASE/f'inactive-inputs-{device}.json')], check=True)
    assert sha(exe) == h
    r = read(BASE/'tested-binaries.json'); r[exe.name] = h; write(BASE/'tested-binaries.json', r)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('analyze', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[parser.parse_args().action]()
