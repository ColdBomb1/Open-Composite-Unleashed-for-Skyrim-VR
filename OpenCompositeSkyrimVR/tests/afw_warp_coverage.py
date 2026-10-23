"""V268: recover valid previous-eye coverage outside the real-eye frustum."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_owned_warp as prior
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v268-warp-coverage'
PRIOR = BASE.parent / 'v267-owned-warp'
SHADERS = prior.SHADERS
read, write = prior.read, prior.write
_configure_prior = prior.configure
CHANGED = {'gather.hlsl', 'AFWFinishedEyeVisibilityTests.h', 'AFWFinishedEyeWorldTests.cpp'}
PYTHON_TESTS = ('test_afw_selected_eye.py', 'test_afw_selected_depth_copy.py',
                'test_afw_selected_water.py', 'test_afw_owned_warp.py', 'test_afw_reduced_readback.py')


def configure():
    prior.BASE = BASE
    _configure_prior()
    prior.capture.VERSION = 268
    prior.capture.verify = verify


def invoke(args, log):
    with log.open('w') as output:
        subprocess.run(list(map(str, args)), check=True, stdout=output, stderr=subprocess.STDOUT)


def compile_programs(source, output):
    output.mkdir(parents=True, exist_ok=True)
    job = output / 'compile.json'
    write(job, dict(compileSource=str(source)))
    binary = INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    invoke([binary, 'hardware', job, output], output / 'compile.txt')
    return read(output / 'programs.json')


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR / 'selected-eye-report.json')['complete']
    job = read(PRIOR / 'scene-job.json')
    job.update(finishedWarpPrograms=read(BASE / 'shaders/programs.json'),
               candidateDefinition='V268 offscreen private-frame warp; retain validated history outside current-eye field of view; unchanged current samples and motion rejection')
    write(BASE / 'scene-job.json', job)
    for name in ('known-programs.json', 'capture.request'):
        shutil.copyfile(PRIOR / name, BASE / name)
    return job


def saved_inputs():
    """Locate the exact uploaded camera bytes used by the captured consumer."""
    import numpy as np
    report = read(PRIOR / 'selected-eye-report.json')
    outputs = report['finishedOutputs'][-2:]
    assert len(outputs) == 2 and outputs[1]['frame'] == outputs[0]['frame'] + 1
    vertex = read(PRIOR / 'saved-inputs.json')['frames'][0]['vertex']
    frames = []
    for output in outputs:
        runtime = PRIOR / 'runtime' / output['run']
        warp = next(w for w in report['warps'] if w['frame'] == output['frame'])
        cameras = warp['camera']['cameras']
        candidates = []
        for file in (runtime / 'cpu-constants').glob('*.bin'):
            if file.stat().st_size != 1408:
                continue
            a = np.frombuffer(file.read_bytes(), dtype='<f4')
            # Compare uploaded view, VP and origin, not just the head pose. A
            # reflection or earlier pass may carry the same origin.
            matches = True
            for eye, camera in enumerate(cameras):
                vp = a[64 + eye * 16:80 + eye * 16].reshape(4, 4).T.copy()
                vp[:, 2] *= np.float32(.9999979734420776)
                matches &= np.array_equal(a[eye * 16:eye * 16 + 16].reshape(4, 4).T.flatten(), camera['view'])
                matches &= np.array_equal(vp.flatten(), camera['vp'])
                matches &= np.array_equal(a[320 + eye * 4:323 + eye * 4], camera['origin'])
            if matches:
                candidates.append(file)
        assert candidates, ('captured camera upload missing', output['frame'])
        frame = {k: output[k] for k in ('frame', 'eye', 'width', 'height')}
        frame.update(minDepth=0., maxDepth=.9999979734420776, vertex=vertex,
                     camera=dict(path=str(candidates[0]), sha256=sha(candidates[0])))
        for plane in output['planes']:
            frame[plane['plane']] = dict(path=str(runtime / 'finished-frames' / plane['file']), sha256=plane['sha256'])
        frame['capturedWarp'] = warp
        frames.append(frame)
    return frames


def replay(programs, frames, name):
    job = BASE / f'{name}-inputs.json'
    write(job, dict(programs=programs, frames=frames))
    output = BASE / name
    invoke([INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe', 'hardware', job, output], BASE / f'{name}.txt')
    result = read(output / 'result.json')
    assert result['passed'] and result['debugWarnings'] == 0
    return output


def compare(old_directory, new_directory, frames, exact_runtime=False):
    import numpy as np
    from PIL import Image
    comparisons = []
    for index, frame in enumerate(frames):
        name = f"{frame['frame']}-eye{1-frame['eye']}-world.bin"
        old_path, new_path = old_directory / name, new_directory / name
        shape = (frame['height'], frame['width'], 4)
        old = np.fromfile(old_path, dtype='u1').reshape(shape)
        new = np.fromfile(new_path, dtype='u1').reshape(shape)
        occupied = old[:, :, 3] > 0
        assert np.array_equal(old[occupied], new[occupied]), 'previously valid samples changed'
        assert np.array_equal(old[:, :, 3] == 255, new[:, :, 3] == 255), 'current ownership changed'
        if not index:
            assert np.array_equal(old, new), 'first frame must not gain invented history'
        if exact_runtime and index:
            report = read(PRIOR / 'selected-eye-report.json')
            runtime = PRIOR / 'runtime' / report['finishedOutputs'][-1]['run'] / 'warped-frames'
            assert sha(old_path) == sha(runtime / name), 'baseline does not reproduce captured warp'
        Image.fromarray(new[:, :, :3]).save(new_path.with_suffix('.png'))
        before = int(np.count_nonzero(occupied))
        after = int(np.count_nonzero(new[:, :, 3]))
        comparisons.append(dict(frame=frame['frame'], sourceEye=frame['eye'], pixels=frame['width'] * frame['height'],
                                before=before, after=after, added=after-before, retainedSamplesExact=True,
                                baselineSHA256=sha(old_path), candidateSHA256=sha(new_path)))
    assert comparisons[1]['added'] > comparisons[1]['pixels'] * .15, 'expected peripheral coverage not recovered'
    return comparisons


def tests():
    BASE.mkdir(exist_ok=True)
    invoke(['cmake', '--build', INPUT / 'build/vs', '--config', 'Release', '--target', 'OCUAFWFinishedWorldTests', '--parallel', '4'], BASE / 'build.txt')
    old_source = BASE / 'baseline-shaders'
    old_source.mkdir(exist_ok=True)
    for name in ('mesh.hlsl', 'gather.hlsl'):
        shutil.copyfile(PRIOR / 'source-snapshots' / name, old_source / name)
    old_programs = compile_programs(old_source, BASE / 'baseline-bytecode')
    programs = compile_programs(SHADERS, BASE / 'shaders')
    frames = saved_inputs()
    old = replay(old_programs, frames, 'baseline')
    new = replay(programs, frames, 'candidate')
    comparisons = dict(v267=compare(old, new, frames, exact_runtime=True))
    earlier = read(PRIOR / 'saved-inputs.json')['frames']
    old = replay(old_programs, earlier, 'earlier-baseline')
    new = replay(programs, earlier, 'earlier-candidate')
    comparisons['v266'] = compare(old, new, earlier)
    binary = INPUT / 'build/vs/Release/OCUAFWFinishedWorldTests.exe'
    for device in ('hardware', 'warp'):
        invoke([binary, 'synthetic', BASE / f'world-{device}', SHADERS / 'mesh.hlsl', device], BASE / f'world-{device}.txt')
        assert read(BASE / f'world-{device}/result.json')['complete']
    for pattern in PYTHON_TESTS:
        invoke([sys.executable, '-m', 'unittest', 'discover', '-s', Path(__file__).parent, '-p', pattern], BASE / f'{pattern}.txt')
    write(BASE / 'coverage-proof.json', dict(passed=True, comparisons=comparisons,
         compilerSHA256=sha(INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe'), worldTestSHA256=sha(binary),
         sources={name: sha(SHADERS / name) for name in ('mesh.hlsl', 'gather.hlsl')},
         gpuDevices=['hardware', 'warp'], productionReady=False, performanceMeasured=False))
    prepare()


def verify():
    job = prepare()
    old = read(PRIOR / 'verification.json')
    original = read(PRIOR / 'scene-job.json')
    allowed = {'candidateDefinition', 'finishedWarpPrograms'}
    assert {k:v for k,v in job.items() if k not in allowed} == {k:v for k,v in original.items() if k not in allowed}
    assert (job['width'], job['height']) == (7294, 3647)
    configure()
    receipt = read(BASE / 'deployment.json') if (BASE / 'deployment.json').exists() else {}
    if receipt.get('status') == 'deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup'])) == item['sha256']
            expected = receipt['candidateInputSHA256'] if Path(item['path']).suffix == '.dll' else receipt['testIniSHA256']
            assert sha(Path(item['path'])) == expected
        assert sha(prior.MARKER) == sha(BASE / 'scene-job.json')
    else:
        baseline()
    installed_sources()
    assert sha(GAME / 'Data/SKSE/Plugins/CommunityShaders.dll') == prior.capture.ORIGINAL_CS
    proof = read(BASE / 'coverage-proof.json')
    assert proof['passed'] and proof['sources'] == {name:sha(SHADERS / name) for name in ('mesh.hlsl', 'gather.hlsl')}
    assert proof['compilerSHA256'] == sha(INPUT / 'build/vs/Release/OCUAFWFinishedWarpTests.exe')
    assert proof['worldTestSHA256'] == sha(INPUT / 'build/vs/Release/OCUAFWFinishedWorldTests.exe')
    for device in ('hardware', 'warp'):
        assert read(BASE / f'world-{device}/result.json')['complete']
        assert 'HISTORY VISIBILITY GPU PASS' in (BASE / f'world-{device}.txt').read_text()
    for pattern in PYTHON_TESTS:
        assert '\nOK\n' in (BASE / f'{pattern}.txt').read_text()
    assert sha(INPUT / 'build/vs/Release/OpenCompositeInput.dll') == old['candidateInputSHA256']
    sources = []
    for source in old['sourceFiles']:
        assert sha(Path(source['snapshot'])) == source['sha256']
        path = Path(source['path'])
        if path.name not in CHANGED:
            assert sha(path) == source['sha256'], str(path)
        sources.append(path)
    assets = {asset['path']:asset for asset in old['assets'] + old['reusedAssets']}
    for asset in assets.values():
        assert sha(Path(asset['path'])) == asset['sha256'], asset['path']
    for program in job['finishedWarpPrograms']:
        assert sha(Path(program['path'])) == program['sha256']
    snapshots = BASE / 'source-snapshots'; snapshots.mkdir(exist_ok=True)
    sources += [Path(__file__), ROOT / 'OpenCompositeSkyrimVR/tests/AFWFinishedEyeVisibilityTests.h']
    source_files = []
    for source in sorted(set(sources)):
        target = snapshots / source.name
        shutil.copyfile(source, target)
        source_files.append(dict(path=str(source), snapshot=str(target), sha256=sha(source)))
    local = [BASE / 'coverage-proof.json', BASE / 'scene-job.json', BASE / 'capture.request', BASE / 'known-programs.json']
    local += list(BASE.glob('*-inputs.json')) + list(BASE.glob('world-*.txt'))
    local += [BASE / f'{pattern}.txt' for pattern in PYTHON_TESTS]
    local += [BASE / f'world-{device}/result.json' for device in ('hardware', 'warp')]
    local += [Path(p['path']) for p in job['finishedWarpPrograms']]
    for name in ('baseline', 'candidate', 'earlier-baseline', 'earlier-candidate'):
        local += list((BASE / name).glob('*.bin')) + [BASE / name / 'result.json']
    write(BASE / 'verification.json', dict(passed=True, baseline=old['baseline'], sourceFiles=source_files,
          assets=[dict(path=str(p),sha256=sha(p)) for p in local], reusedAssets=list(assets.values()),
          candidateInputSHA256=old['candidateInputSHA256'], jobSHA256=sha(BASE / 'scene-job.json'),
          wholePipelineReady=False, performanceMeasured=False))
    print('V268 verified: saved-frame coverage recovery; valid samples unchanged; source-only inputs.')


def deploy():
    configure()
    assert not prior.MARKER.exists()
    prior.capture.deploy()
    receipt = read(BASE / 'deployment.json')
    receipt['created'].append(str(prior.MARKER))
    receipt.update(offscreenCompactScene=True, captureTrigger='world-menu-cycle-v1', connectedFrame=False, performanceMeasured=False)
    write(BASE / 'deployment.json', receipt)
    shutil.copyfile(BASE / 'scene-job.json', prior.MARKER)
    shutil.copyfile(BASE / 'capture.request', GAME / 'NativePipelineCapture.request')
    shutil.copyfile(INPUT / 'build/vs/Release/OpenCompositeInput.dll', BASE / 'tested-OpenCompositeInput.dll')
    assert sha(prior.MARKER) == sha(BASE / 'scene-job.json')
    print('V268 private warp coverage capture armed; Skyrim was not launched.')


def collect():
    configure()
    prior.capture.collect()
    execution = read(BASE / 'execution-report.json')
    rows = [(path.parent.name, json.loads(line)) for path in (BASE / 'runtime').glob('*/compact-scene.jsonl') for line in path.open()]
    deferred = prior.merge_deferred_files(rows)
    result = prior.analyze(rows, bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']))
    result['deferredFilesComplete'] = deferred
    result['complete'] &= deferred
    headers = [r for _, r in rows if r.get('event') == 'header']
    job = read(BASE / 'scene-job.json')
    for name in ('burley', 'deferred'):
        result[f'applied{name.title()}Cameras'] = bool(headers) and all(r.get(f'{name}CoordinateCameras') == job[f'{name}CoordinateProgram']['cameras'] for r in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    result['outputFiles'] = prior.analyze_files(result.get('finishedOutputs', []))
    result['warpFiles'] = prior.analyze_warp_files(rows)
    for name in ('outputFiles', 'warpFiles'):
        result['complete'] &= len(result[name]) == 2 and all(r['verified'] for r in result[name])
    write(BASE / 'selected-eye-report.json', result)
    print('V268 private warp pipeline:', result['complete'])


def restore():
    configure()
    prior.restore()


prior.configure = configure


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('tests', 'prepare', 'verify', 'deploy', 'collect', 'restore'))
    globals()[parser.parse_args().action]()
