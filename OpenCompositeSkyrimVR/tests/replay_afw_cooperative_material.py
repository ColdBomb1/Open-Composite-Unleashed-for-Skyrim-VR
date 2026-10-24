"""Compare V331 to V330 on frozen native and reduced source pairs, without a headset."""
import argparse
import statistics
import subprocess
import numpy as np
from prepare_afw_direct_edges import ART, INPUT, read, write


def main(timing=False):
    out = ART/'v331-direct-render-benchmark'
    base = read(ART/'v330-direct-render-benchmark/warp-programs.json')
    candidate = read(out/'warp-programs.json')
    results = []
    for source in sorted((ART/'v325-direct-render-benchmark/recorded-appearance').glob('*/job.json')):
        if timing and not source.parent.name.startswith('reduced-'):
            continue
        folder = out/('cooperative-cost' if timing else 'cooperative-replay')/source.parent.name
        folder.mkdir(parents=True, exist_ok=True)
        job = read(source)
        job.update(worldPrograms=candidate, benchmark=timing)
        job['frames'][0]['history'].update(
            referenceHistoryScatter=base['historyPrimaryWorld'][0], referenceCurrentScatter=base['historySecondaryWorld'][0],
            referenceHistoryGather=base['historyPrimaryWorld'][1], referenceCurrentGather=base['historySecondaryWorld'][1],
            referenceMaterialMotion=base['materialMotion'], referenceCacheUsability=True, referenceFusedResolve=True,
            geometryComparison=False, measureTiming=timing, profileStages=timing, profileDispatches=timing)
        write(folder/'job.json', job)
        with (folder/'run.log').open('w') as log:
            subprocess.run([str(INPUT/'build/vs/Release/OCUAFWFinishedWaterTests.exe'), 'hardware',
                            str(folder/'job.json'), str(folder)], check=True, stdout=log, stderr=subprocess.STDOUT)
        report = read(folder/'result.json')
        result = report['frames'][0]
        a = np.fromfile(folder/'reference.bin', dtype=np.uint8).reshape(-1,4).astype(np.int16)
        b = np.fromfile(folder/'candidate.bin', dtype=np.uint8).reshape(-1,4).astype(np.int16)
        delta = np.abs(a-b)
        result.update(maxColorDifferenceCodes=int(delta[:,:3].max()), meanColorDifferenceCodes=float(delta[:,:3].mean()))
        assert result['depthExact'] and result['ownershipExact'] and result['confidenceExact']
        assert result['maxColorDifferenceCodes'] <= 1 and result['meanColorDifferenceCodes'] < .001
        assert not report['debugWarnings']
        row = dict(capture=source.parent.name, debugWarnings=report['debugWarnings'], **result)
        if timing:
            row['referenceMs'] = statistics.mean(x['timing']['medianMs'] for x in result['timing'] if not x['candidate'])
            row['candidateMs'] = statistics.mean(x['timing']['medianMs'] for x in result['timing'] if x['candidate'])
            row['savedMs'] = row['referenceMs']-row['candidateMs']
        results.append(row)
        write(out/('cooperative-cost.json' if timing else 'cooperative-replay.json'), results)
        print(source.parent.name, dict(changedPixels=row['changedPixels'], maxCodes=row['maxColorDifferenceCodes'],
              depthExact=row['depthExact'], savedMs=row.get('savedMs')), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--timing', action='store_true')
    main(parser.parse_args().timing)
