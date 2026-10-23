"""Validate the V124 tone dependency experiment and its native-grid comparison."""
import argparse
import json
from pathlib import Path
from afw_render_only_report import report as render_report
from afw_finished_compare_report import fields


def report(backend, inp):
    result = render_report(backend, inp)
    result['sourceTimingProtocol'] = result['version']
    result['version'] = 'V124'
    reasons = result['reasons']
    ready = False
    rows = []
    prior = None
    keys = ('queued', 'cropped', 'full', 'eye0', 'eye1', 'crop0', 'crop1', 'nativePixels', 'issuedPixels')
    for line in inp.splitlines():
        try:
            if 'AFW LazyPost V124 ready=' in line:
                f = fields(line)
                if any(f.get(k) not in ('1', 'true') for k in ('ready', 'originalTone', 'currentFinalMap', 'GPUConstantSnapshot', 'fullFallback')):
                    reasons.append('Lazy tone guard or parameter hook unavailable')
                else:
                    ready = True
            if 'AFW LazyPost V124 frame ' not in line:
                continue
            f = fields(line)
            seq, eye = int(f['seq']), int(f['eye'])
            counts = {k: int(f[k]) for k in keys}
            if (seq <= 0 or eye not in (0, 1) or eye != seq % 2 or f.get('pending') not in ('0', 'false') or f.get('restored') not in ('1', 'true')
                    or min(counts.values()) < 0 or counts['queued'] != counts['cropped'] + counts['full']
                    or counts['eye0'] + counts['eye1'] != counts['queued']
                    or counts['crop0'] + counts['crop1'] != counts['cropped']
                    or counts['crop0'] > counts['eye0'] or counts['crop1'] > counts['eye1']
                    or counts['issuedPixels'] > counts['nativePixels']
                    or (prior and (seq <= prior['seq'] or any(counts[k] < prior[k] for k in keys)))):
                reasons.append('Invalid or unrestored lazy tone receipt')
                continue
            prior = dict(seq=seq, eye=eye, **counts)
            rows.append(prior)
        except (KeyError, ValueError, OverflowError):
            reasons.append('Malformed lazy tone receipt')
    if not ready or not rows or {r['eye'] for r in rows} != {0, 1}:
        reasons.append('Both physical eyes lack live lazy tone evidence')
    if prior and (not prior['crop0'] or not prior['crop1'] or prior['nativePixels'] <= prior['issuedPixels']):
        reasons.append('Tone work reduction not witnessed for both eyes')
    if result['rejected'].get('post_audit', 0):
        reasons.append('Unexpected per-pass instrumentation in V124')
    result['toneExposureBloomRetained'] = False
    result['exposureBloomRetained'] = True
    result['toneOptimization'] = dict(
        ready=ready, logReceipts=len(rows), last=prior,
        originalShader=True, actualFinalSamplingMap=True,
        gpuConstantSnapshot=True, fullOriginalFallback=True,
        pixelWorkReductionPercent=(100 * (1-prior['issuedPixels']/prior['nativePixels'])
                                   if prior and prior['nativePixels'] else None),
        limit='Pixel counters exclude native phases and do not measure isolated tone GPU time.')
    result['complete'] = not reasons and result['complete']
    result['reasons'] = list(dict.fromkeys(reasons))
    result['savingsCapEstablished'] = False
    return result


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('backend', type=Path)
    p.add_argument('input', type=Path)
    p.add_argument('output', type=Path)
    args = p.parse_args()
    r = report(args.backend.read_text(encoding='utf-8-sig', errors='replace'),
               args.input.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.write_text(json.dumps(r, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({k: r[k] for k in ('complete', 'reasons', 'comparison', 'toneOptimization')}, indent=2))
    raise SystemExit(0 if r['complete'] else 1)
