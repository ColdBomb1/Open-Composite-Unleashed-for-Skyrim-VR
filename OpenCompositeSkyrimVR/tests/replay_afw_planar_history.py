"""Frozen source-only A/B for plane reconstruction; never deploys or captures."""
import argparse
import subprocess
from prepare_afw_direct_edges import ART, INPUT, read, write


def main(timing=False):
    root = ART / 'v328-direct-render-benchmark'
    candidate = read(root / 'warp-programs.json')
    baseline = read(ART / 'v325-direct-render-benchmark/warp-programs.json')
    records = []
    for source in sorted((ART / 'v325-direct-render-benchmark/recorded-appearance').glob('*/job.json')):
        if timing and source.parent.name != 'reduced-4318-eye0':
            continue
        job = read(source)
        job.update(worldPrograms=candidate, benchmark=timing)
        history = job['frames'][0]['history']
        history.update(referenceHistoryGather=baseline['historyPrimaryWorld'][1],
            referenceCurrentGather=baseline['historySecondaryWorld'][1],
            referenceMaterialMotion=baseline['materialMotion'],
            geometryComparison=True, measureTiming=timing)
        if source.parent.name == 'reduced-4318-eye0' and not timing:
            history['stageCrop'] = [400, 1350, 900, 280]
        out = root / ('plane-cost' if timing else 'plane-replay') / source.parent.name
        out.mkdir(parents=True, exist_ok=True)
        write(out / 'job.json', job)
        with (out / 'run.txt').open('w') as log:
            subprocess.run([str(INPUT / 'build/vs/Release/OCUAFWFinishedWaterTests.exe'),
                'hardware', str(out / 'job.json'), str(out)],
                check=True, stdout=log, stderr=subprocess.STDOUT)
        result = read(out / 'result.json')
        frame = result['frames'][0]
        records.append(dict(capture=source.parent.name, debugWarnings=result['debugWarnings'], **frame))
        print(source.parent.name, 'changed', frame['changedPixels'],
            'coverage lost/gained', frame['coverageLost'], frame['coverageGained'], flush=True)
        if timing:
            print([(t['candidate'], t['timing']['medianMs']) for t in frame['timing']], flush=True)
    write(root / ('plane-cost.json' if timing else 'plane-replay.json'), dict(
        nativeTargetInputs=0, gamePerformanceMeasured=False, records=records))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--timing', action='store_true')
    main(parser.parse_args().timing)
