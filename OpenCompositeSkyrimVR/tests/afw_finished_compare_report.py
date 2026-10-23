"""Report V117 settled player-view-to-XR GPU intervals, not app GPU busy time."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import re
import statistics

METRICS = ('engineMs', 'boundaryCopiesMs', 'reconstructionMs', 'uploadsMs', 'totalMs')


def fields(line):
    return dict(re.findall(r'(\w+)=([^\s]+)', line))


def stats(values):
    values = sorted(values)
    return dict(samples=len(values), median=statistics.median(values),
                mean=statistics.mean(values), p95=values[math.ceil(.95 * len(values)) - 1])


def report(backend, input_log='', minimum=200, version='V117'):
    rows = defaultdict(list)
    rejected = Counter()
    reasons = []
    seen = set()
    phase_receipts = []
    post_eyes = set()
    post_ready = False
    for line in input_log.splitlines():
        if f'AFW FinishedPost {version} ready=1' in line:
            post_ready = True
        if f'AFW FinishedPost {version} final ' in line:
            f = fields(line)
            if (f.get('originalShader'), f.get('currentSamplingMap'), f.get('restored')) != ('1', 'original', '1'):
                reasons.append('Final color state or sampling map failure')
            if int(f.get('issuedPixels', 0)) < int(f.get('nativePixels', 0)):
                post_eyes.add(int(f['eye']))
        if 'observer failure' in line or 'AFW EngineEye unexpected' in line:
            reasons.append('Engine observer failure')
    for line in backend.splitlines():
        if 'AFW FinishedEye V115 STOPPED' in line:
            reasons.append('Finished pipeline stopped')
        if f'AFW FinishedCompare {version} phase=' in line:
            phase_receipts.append(fields(line))
        if f'AFW FinishedTiming {version} sample ' not in line:
            continue
        f = fields(line)
        try:
            sequence, phase, ordinal, bits, reason = (int(f[k]) for k in ('seq', 'phase', 'ordinal', 'markers', 'reason'))
            if f.get('valid') != '1' or f.get('disjoint') != '0' or reason:
                rejected['invalid_query'] += 1
                continue
            if f.get('reference') != 'overscan_canvas':
                reasons.append('Wrong native reference')
                continue
            if phase not in range(4) or not sequence or ordinal <= 0:
                reasons.append('Invalid frame identity')
                continue
            if sequence in seen:
                reasons.append('Duplicate frame sequence')
                continue
            seen.add(sequence)
            native = phase in (0, 3)
            if f.get('mode') != ('canvas_native' if native else 'finished_afw'):
                reasons.append('Mode does not match phase')
                continue
            expected = 481 if native else 511
            if bits != expected:
                reasons.append('Missing or unexpected GPU boundary markers')
                continue
            values = {k: float(f[k]) for k in METRICS}
            if not all(math.isfinite(v) and v >= 0 for v in values.values()) or not 0 < values['totalMs'] < 200:
                reasons.append('Invalid GPU intervals')
                continue
            if abs(sum(values[k] for k in METRICS[:-1]) - values['totalMs']) > .000004:
                reasons.append('GPU interval sum mismatch')
                continue
            if native and values['boundaryCopiesMs'] != 0:
                reasons.append('Native sample contains AFW boundary copies')
                continue
            if f.get('settle') not in ('0', '1') or (ordinal <= 120) != (f['settle'] == '1'):
                reasons.append('Settling receipt mismatch')
                continue
            if f['settle'] == '1':
                rejected['settling'] += 1
                continue
            values['sequence'] = sequence
            rows[phase].append(values)
        except (KeyError, ValueError, OverflowError):
            reasons.append('Malformed timing receipt')
    expected_receipts = [(p, p * 512, int(p == 4)) for p in range(5)]
    try:
        actual = [(int(f['phase']), int(f['frames']), int(f['completed'])) for f in phase_receipts]
        if actual != expected_receipts:
            reasons.append('ABBA complete-pair schedule incomplete or duplicated')
    except (KeyError, ValueError):
        reasons.append('Malformed comparison schedule')
    if not post_ready or post_eyes != {0, 1}:
        reasons.append('Selected final color pass not verified for both physical eyes')
    for phase in range(4):
        if len(rows[phase]) < minimum:
            reasons.append(f'Insufficient settled samples in phase {phase}')
        if phase in (1, 2) and {r['sequence'] & 1 for r in rows[phase]} != {0, 1}:
            reasons.append(f'Missing alternating source eye in phase {phase}')
    phases = {str(p): {k: stats([r[k] for r in rr]) for k in METRICS} for p, rr in rows.items() if rr}
    modes = {}
    for name, pp in (('canvas_native', (0, 3)), ('finished_afw', (1, 2))):
        rr = [r for p in pp for r in rows[p]]
        if rr:
            modes[name] = {k: stats([r[k] for r in rr]) for k in METRICS}
    drift = {}
    for name, pp in (('native', (0, 3)), ('afw', (1, 2))):
        if all(str(p) in phases for p in pp):
            a, b = (phases[str(p)]['totalMs']['median'] for p in pp)
            drift[name] = 100 * abs(a - b) / max(a, b)
    delta = None
    if len(modes) == 2:
        n, a = (modes[name]['totalMs']['median'] for name in ('canvas_native', 'finished_afw'))
        delta = dict(intervalSavedMs=n-a, intervalReductionPercent=100*(n-a)/n)
    return dict(version=version, complete=not reasons, reasons=sorted(set(reasons)),
                reference='native_stereo_on_AFW_overscan_canvas',
                boundary='native_player_view_entry_to_second_XR_image_queued',
                includesGPUQueueIdle=True, includesPrePlayerWork=False,
                ordinaryNativeComparison=False, acceptedV93Comparison=False,
                appGPUBusyTime=False, phases=phases, modes=modes, comparison=delta,
                driftPercent=drift, driftWarning=any(v > 10 for v in drift.values()),
                rejected=dict(rejected), selectedFinalPassBothEyes=post_eyes == {0, 1})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('input_log', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--minimum', type=int, default=200)
    parser.add_argument('--version', choices=('V117','V118'), default='V117')
    args = parser.parse_args()
    result = report(args.backend_log.read_text(encoding='utf-8-sig', errors='replace'),
                    args.input_log.read_text(encoding='utf-8-sig', errors='replace'), args.minimum, args.version)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, indent=2))
    return 0 if result['complete'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
