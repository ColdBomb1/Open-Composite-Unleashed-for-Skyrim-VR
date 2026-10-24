"""Compare V330 background preparation on recorded worlds before a headset run.

The player mask places a synthetic foreground layer (including missing-color
pixels). This checks composition; it is not a native player-raster comparison.
"""
import argparse
import statistics
import subprocess
from prepare_afw_direct_edges import ART, INPUT, read, write, sha


def main(timing=False):
    out = ART/'v330-direct-render-benchmark'
    manifest = read(out/'warp-programs.json')
    reference = read(out/'background-tests.json')['referencePrograms']
    results = []
    for source in sorted((ART/'v329-direct-render-benchmark/fused-replay').glob('*/job.json')):
        if timing and not source.parent.name.startswith('reduced-'):
            continue
        folder = out/('background-cost' if timing else 'background-replay')/source.parent.name
        folder.mkdir(parents=True, exist_ok=True)
        world = read(source)
        world.update(worldPrograms=manifest, benchmark=False)
        world['frames'][0]['history'].update(saveCompositionInputs=True, measureTiming=False)
        write(folder/'world-job.json', world)
        with (folder/'world.log').open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'), 'hardware',
                            str(folder/'world-job.json'), str(folder)], check=True, stdout=log, stderr=subprocess.STDOUT)
        f = world['frames'][0]

        def asset(path):
            return dict(path=str(path), sha256=sha(path))

        job = dict(compositionCost=True, benchmark=timing, debug=not timing,
                   width=f['width'], height=f['height'], worldColor=asset(folder/'candidate.bin'),
                   worldDepth=asset(folder/'composition-depth.bin'), confidence=asset(folder/'composition-confidence.bin'),
                   playerMask=f['history']['appearance']['player'], sourceColor=f['world'],
                   referencePrograms=reference, candidatePrograms=manifest)
        write(folder/'job.json', job)
        with (folder/'run.log').open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedCost.exe'), 'hardware',
                            str(folder/'job.json'), str(folder/'result.json')], check=True, stdout=log, stderr=subprocess.STDOUT)
        result = read(folder/'result.json')
        assert result['passed'] and result['pixelsExact'] and result['depthExact'] and not result['debugWarnings']
        row = dict(capture=source.parent.name, **result)
        if timing:
            t = result['timing']
            row['referenceMs'] = statistics.mean(x['timing']['medianMs'] for x in t if not x['candidate'])
            row['candidateMs'] = statistics.mean(x['timing']['medianMs'] for x in t if x['candidate'])
            row['savedMs'] = row['referenceMs']-row['candidateMs']
        results.append(row)
        write(out/('background-cost.json' if timing else 'background-replay.json'), results)
        print(source.parent.name, 'color/depth exact', row.get('savedMs', ''), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--timing', action='store_true')
    main(parser.parse_args().timing)
