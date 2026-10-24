"""Offline A/B for a performance batch, against any compatible finished-eye pack.

Defaults compare the entire V332 batch to the last headset-tested V330 pack.
Use --reference-version 331 to isolate the additional gather optimization.
Runs the four frozen native/reduced source pairs; --timing uses the reduced pair
and warmed ABBA intervals. No current native target image enters reconstruction.
"""
import argparse
import statistics
import subprocess
import numpy as np
from prepare_afw_direct_edges import ART, INPUT, read, write, sha


def main(version=332, reference_version=330, timing=False):
    out = ART/f'v{version}-direct-render-benchmark'
    reference_path = ART/f'v{reference_version}-direct-render-benchmark/warp-programs.json'
    candidate_path = out/'warp-programs.json'
    base, candidate = read(reference_path), read(candidate_path)
    label = f'batch-vs{reference_version}-'+('cost' if timing else 'replay')
    results = []
    sources = sorted((ART/'v325-direct-render-benchmark/recorded-appearance').glob('*/job.json'))
    assert len(sources) == 4, 'Expected the four frozen source pairs'
    for source in sources:
        if timing and not source.parent.name.startswith('reduced-'):
            continue
        folder = out/label/source.parent.name
        folder.mkdir(parents=True, exist_ok=True)
        job = read(source)
        job.update(worldPrograms=candidate, benchmark=timing)
        job['frames'][0]['history'].update(
            referenceHistoryScatter=base['historyPrimaryWorld'][0], referenceCurrentScatter=base['historySecondaryWorld'][0],
            referenceHistoryGather=base['historyPrimaryWorld'][1], referenceCurrentGather=base['historySecondaryWorld'][1],
            referenceMaterialMotion=base['materialMotion'], referenceCooperativeMaterial=base.get('cooperativeMaterial', False),
            referenceCacheUsability=base['cacheUsability'], referenceFusedResolve='waterFusedResolve' in base,
            geometryComparison=False, measureTiming=timing, profileStages=timing, profileDispatches=timing)
        # This harness isolates projection/material changes. Resolve must match.
        assert base['waterFusedResolve']['sha256'] == candidate['waterFusedResolve']['sha256']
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
        assert not result['coverageLost'] and not result['coverageGained']
        assert result['maxColorDifferenceCodes'] <= 1 and result['meanColorDifferenceCodes'] < .001
        assert not report['debugWarnings']
        row = dict(capture=source.parent.name, debugWarnings=report['debugWarnings'], **result)
        if timing:
            row['referenceMs'] = statistics.mean(x['timing']['medianMs'] for x in result['timing'] if not x['candidate'])
            row['candidateMs'] = statistics.mean(x['timing']['medianMs'] for x in result['timing'] if x['candidate'])
            row['savedMs'] = row['referenceMs']-row['candidateMs']
        results.append(row)
        write(out/(label+'.json'), dict(version=version, referenceVersion=reference_version,
              candidateSHA256=sha(candidate_path), referenceSHA256=sha(reference_path),
              gamePerformanceMeasured=False, results=results))
        print(source.parent.name, dict(changedPixels=row['changedPixels'], maxCodes=row['maxColorDifferenceCodes'],
              depthExact=row['depthExact'], savedMs=row.get('savedMs')), flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version', type=int, default=332)
    parser.add_argument('--reference-version', type=int, default=330)
    parser.add_argument('--timing', action='store_true')
    args = parser.parse_args()
    main(args.version, args.reference_version, args.timing)
