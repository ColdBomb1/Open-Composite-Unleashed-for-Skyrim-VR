"""Bounded, reproducible cost measurements on saved full-resolution AFW inputs.

Run after the regression suite, without other GPU tests running. These are
component costs, never a replacement for same-scene native/full-AFW timings.
"""
import argparse
import json
from pathlib import Path
import subprocess
from verify_afw_compact_boundaries import ROOT, INPUT, sha


def read(path): return json.loads(path.read_text())
def write(path, value): path.write_text(json.dumps(value, indent=2) + '\n')


def run(fixtures, output):
    output.mkdir(parents=True, exist_ok=True)
    world = read(fixtures / 'private-player-inputs.json')
    world['programs'] = world.pop('worldPrograms')
    scene = read(fixtures / 'scene-job.json')
    assert [p['sha256'] for p in world['programs']] == [p['sha256'] for p in scene['finishedWarpPrograms']]
    assert len(world['frames']) >= 2
    for frame in world['frames']:
        mask = fixtures / 'hardware' / f"{frame['frame']}-eye{frame['eye']}-mask.bin"
        assert mask.stat().st_size == frame['width'] * frame['height']
        frame['mask'] = dict(path=str(mask.resolve()), sha256=sha(mask))
    world.update(debug=False, iterations=8, samples=9)
    write(output / 'world-job.json', world)
    water = read(fixtures / 'coherent-captured.json'); water['benchmark'] = True
    write(output / 'water-job.json', water)
    binary = INPUT / 'build/vs/Release'
    calls = [([binary/'OCUAFWFinishedCost.exe', 'hardware', output/'world-job.json', output/'world.json'], 'world.txt'),
             ([binary/'OCUAFWFinishedWaterTests.exe', 'hardware', output/'water-job.json', output/'water'], 'water.txt')]
    for args, log in calls:
        with (output / log).open('w') as stream:
            subprocess.run([str(a) for a in args], check=True, stdout=stream, stderr=subprocess.STDOUT, timeout=120)
    w = read(output / 'world.json'); a = read(output / 'water/result.json')
    assert w['passed'] and a['passed'] and a['coherentModel']['passed']
    result = dict(scope='Saved-input component GPU intervals; no native/full-AFW performance comparison',
                  world=w, water=a['frames'], fixtureDirectory=str(fixtures),
                  worldBinarySHA256=sha(binary/'OCUAFWFinishedCost.exe'), waterBinarySHA256=sha(binary/'OCUAFWFinishedWaterTests.exe'),
                  worldSourceSHA256=sha(ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeWorld.h'),
                  excludes=['Skyrim rendering', 'player geometry/reconstruction', 'UI', 'submission', 'resource allocation', 'input uploads'],
                  summedCostsAreNotMeasuredFrameTime=True, nativeRenderingSuppressed=False)
    write(output / 'result.json', result)
    print(json.dumps(dict(world=[dict(frame=x['frame'], history=x['history'], medianMs=x['medianMs'],
         minMs=x['minimumMs'], maxMs=x['maximumMs']) for x in w['results']],
         water=[dict(frame=x['frame'], medianMs=x['gpuMs']) for x in a['frames']]), indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--fixtures', type=Path, default=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v299-producer')
    p.add_argument('--output', type=Path, default=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v299-producer/component-cost')
    args = p.parse_args(); run(args.fixtures, args.output)
