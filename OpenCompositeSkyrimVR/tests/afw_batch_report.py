"""One-session mirrored comparisons of V44, individual geometry families and all three."""
import argparse
import json
import math
import statistics
from collections import Counter
from pathlib import Path
from afw_engine_eye_report import fields, stats
from afw_render_isolation_report import isolation_report

MASKS = (0, 1, 2, 4, 7, 7, 4, 2, 1, 0)
NAMES = {0: 'V44', 1: 'V44+effects', 2: 'V44+water', 4: 'V44+sky', 7: 'combined'}


def batch_report(input_log, backend_log):
    errors = []
    if 'AFW Batch V1 masks=0,1,2,4,7,7,4,2,1,0 blockFrames=256 preparation=0 warp=0 baseline=V44' not in input_log:
        errors.append('Missing batch schedule contract')
    if 'AFW GeometryEye V1 requested=7 ready=1' not in input_log:
        errors.append('Geometry family policy not enabled')
    primary = isolation_report(input_log, backend_log)
    if not primary['validComparison']:
        errors.append('Primary native/combined comparison invalid')
    current = input_log.rsplit('AFW Batch restart ', 1)[-1]
    boundaries = {}
    for line in current.splitlines():
        if 'AFW Batch phase=' not in line:
            continue
        row = fields(line)
        phase = int(row['phase'])
        if phase in boundaries:
            errors.append('Duplicate batch boundary')
        boundaries[phase] = row
    if set(boundaries) != set(range(11)):
        errors.append('Incomplete batch boundaries')
    if len({(b['attempt'], b['taggedVS'], b['taggedPS']) for b in boundaries.values()}) != 1:
        errors.append('Attempt or supported shader set changed during batch')
    if any(int(boundaries[p]['beginTickMs']) >= int(boundaries[p+1]['beginTickMs']) for p in range(10) if p in boundaries and p+1 in boundaries):
        errors.append('Unordered batch boundaries')
    attempt = boundaries.get(0, {}).get('attempt')
    gpu = [fields(line) for line in backend_log.splitlines() if 'AFW Isolation gpu ' in line]
    # GetTickCount64 is a block-assignment clock, not an event identifier.
    # Multiple completed GPU queries can have the same begin tick. Input logs
    # the same published totals with unique seqlock serials; require a bijection
    # with those receipts instead of rejecting legitimate clock collisions.
    published = [fields(line) for line in current.splitlines() if 'AFW EngineEye appGpu ' in line]
    if 0 in boundaries and 10 in boundaries:
        batch_published = [s for s in published if int(boundaries[0]['beginTickMs']) <= int(s['beginTickMs']) < int(boundaries[10]['beginTickMs'])]
        serials = [int(s['serial']) for s in batch_published]
        if any(s <= 0 for s in serials) or any(a >= b for a, b in zip(serials, serials[1:])):
            errors.append('Duplicate or unordered published GPU serial')
    geometry = [fields(line) for line in current.splitlines() if 'AFW GeometryEye sample ' in line and 'section=batch' in line]
    pipeline = [fields(line) for line in current.splitlines() if 'AFW EngineEye sample ' in line]
    compute = {kind: [fields(line) for line in current.splitlines() if f'AFW {kind}Eye sample ' in line]
               for kind in ('Deferred', 'Burley', 'Shadow')}
    blocks = {}
    coverage = {family: 0 for family in (1, 2, 4)}
    for phase, mask in enumerate(MASKS):
        if phase not in boundaries or phase+1 not in boundaries:
            continue
        if int(boundaries[phase]['mask']) != mask:
            errors.append(f'Block {phase}: wrong family mask')
        low, high = int(boundaries[phase]['beginTickMs'])+100, int(boundaries[phase+1]['beginTickMs'])-100
        timings = [s for s in gpu if low <= int(s['beginTickMs']) < high]
        if len(timings) < 16:
            errors.append(f'Block {phase}: fewer than 16 GPU samples')
        receipts = [s for s in published if low <= int(s['beginTickMs']) < high]
        recorded = Counter((int(s['beginTickMs']), float(s['totalMs'])) for s in timings)
        verified = Counter((int(s['beginTickMs']), float(s['gpuMs'])) for s in receipts)
        if recorded != verified:
            errors.append(f'Block {phase}: GPU samples do not match unique published receipts')
        for s in timings:
            render, submit, total = (float(s[key]) for key in ('renderMs', 'submitMs', 'totalMs'))
            if not all(math.isfinite(v) for v in (render, submit, total)) or render <= 0 or submit < 0 or abs(render+submit-total) > .001:
                errors.append(f'Block {phase}: invalid timestamps')
        for eye in (0, 1):
            draws = [s for s in pipeline if int(s['phase']) == phase+10 and int(s['eye']) == eye]
            if len(draws) < 6 or any(s['candidate'] != 'true' or int(s['mono']) <= 0 or s['mono'] != s['confirmedMono'] for s in draws):
                errors.append(f'Block {phase}/{eye}: underlying mono draws unconfirmed')
            for family in (1, 2, 4):
                rows = [s for s in geometry if int(s['phase']) == phase and int(s['eye']) == eye and int(s['family']) == family]
                if len(rows) < 6:
                    errors.append(f'Block {phase}/{eye}/{family}: missing family receipts')
                if len({s['seq'] for s in rows}) != len(rows):
                    errors.append(f'Block {phase}/{eye}/{family}: duplicate family receipt')
                for s in rows:
                    eligible, mono, confirmed = (int(s[key]) for key in ('eligible', 'mono', 'confirmed'))
                    expected = eligible if mask & family else 0
                    if (s['attempt'] != attempt or int(s['mask']) != mask or s['candidate'] != 'true'
                            or min(eligible, mono, confirmed) < 0 or mono != expected or confirmed != mono):
                        errors.append(f'Block {phase}/{eye}/{family}: family policy mismatch')
                    if mask & family:
                        coverage[family] += mono
            for kind, all_rows in compute.items():
                rows = [s for s in all_rows if int(s['phase']) == phase+10 and int(s['eye']) == eye and s.get('trace') == 'false']
                if len(rows) < 6:
                    errors.append(f'Block {phase}/{eye}: missing {kind} receipts')
                for s in rows:
                    q = int(s['qualified'])
                    valid = s['attempt'] == attempt and s['ready'] == 'true' and s['candidate'] == 'true' and not int(s['rejected']) and int(s['taggedCS']) > 0
                    if kind == 'Shadow':
                        valid &= q == 2 and int(s['seen']) == 2 and int(s['skipped']) == 1 and int(s['syncFallback']) == 0
                    else:
                        valid &= q > 0 and int(s['seen']) == q and int(s['reduced']) == q and 0 < int(s['issuedGroups']) < int(s['nativeGroups'])
                    if not valid:
                        errors.append(f'Block {phase}/{eye}: V44 {kind} policy changed')
        blocks[str(phase)] = {'mask': mask, 'name': NAMES[mask], 'publishedSamples': len(receipts),
                              'sharedBeginTicks': len(timings)-len({s['beginTickMs'] for s in timings}),
                              **{k: stats([float(s[k]) for s in timings if math.isfinite(float(s[k]))]) for k in ('renderMs', 'submitMs', 'totalMs')}}
    arms = {}
    if not errors:
        for mask, name in NAMES.items():
            members = [blocks[str(p)] for p, m in enumerate(MASKS) if m == mask]
            arms[str(mask)] = {'name': name, **{key: statistics.mean(b[key]['mean'] for b in members) for key in ('renderMs', 'submitMs', 'totalMs')}}
        baseline = arms['0']['renderMs']
        for row in arms.values():
            row['savedVsV44Ms'] = baseline-row['renderMs']
            row['savedVsV44Percent'] = 100*row['savedVsV44Ms']/baseline
    return {'schema': 2, 'validComparison': not errors, 'invalidReasons': sorted(set(errors)), 'primary': primary,
            'arms': arms or None, 'blocks': blocks,
            'familyCoverage': {str(f): {'confirmedDraws': n, 'exercised': n > 0} for f, n in coverage.items()},
            'limits': 'Mirrored block means require a stable view. Zero-coverage families are untested, not successful optimizations. Individual savings need not add to the combined saving. AFW preparation/generation absent; no theoretical maximum established.'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input_log', type=Path)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = batch_report(args.input_log.read_text(encoding='utf-8-sig', errors='replace'), args.backend_log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: result[k] for k in ('validComparison', 'invalidReasons', 'arms', 'familyCoverage')}))
