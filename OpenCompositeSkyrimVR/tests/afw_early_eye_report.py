"""Join V53 early reservations, actual frame consumption, and sampled depth draws."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from afw_engine_eye_report import fields
from afw_frame_scope_report import frame_report


def early_report(source, backend):
    frame = frame_report(source, backend)
    errors = [] if frame['validFrameProfile'] else ['Frame profile or untraced comparisons invalid']
    if 'AFW EarlyEye V1 ready=true' not in source or 'AFW EarlyDepth hooks ready=true' not in source:
        errors.append('Early eye or depth hooks unavailable')
    current = source.rsplit('AFW Attribution restart ', 1)[-1]
    events = defaultdict(list)
    audits, rows, gpu = {}, defaultdict(list), {}
    try:
        for pos, line in enumerate(current.splitlines()):
            f = fields(line)
            if 'AFW EarlyEye ' in line and any(f'AFW EarlyEye {name} ' in line for name in ('reserve', 'depth', 'world', 'release')):
                name = line.split('AFW EarlyEye ', 1)[1].split()[0]
                events[int(f['token'])].append((name, pos, f))
            elif 'AFW EarlyDepth sample ' in line:
                token = int(f['token'])
                if token in audits:
                    errors.append(f'Duplicate depth sample {token}')
                audits[token] = (pos, f)
            elif 'AFW EarlyDepth row ' in line:
                rows[int(f['token'])].append((pos, f))
            elif 'AFW Attribution frame ' in line and int(f['attempt']) == int(frame['attempt']):
                token = int(f['token'])
                if token in gpu:
                    errors.append(f'Duplicate GPU token {token}')
                gpu[token] = f
        coverage = Counter()
        patterns = {}
        for token, records in events.items():
            if [x[0] for x in records] != ['reserve', 'depth', 'world', 'release']:
                errors.append(f'Incomplete/out-of-order early lifecycle {token}')
                continue
            reserve, depth, world, release = [x[2] for x in records]
            same = ('token', 'entrySeq', 'eye', 'phase', 'attempt')
            if any(any(x[k] != reserve[k] for k in same) or x['valid'] != 'true' for x in (reserve, depth, world, release)):
                errors.append(f'Early identity/policy metadata mismatch {token}')
            seq, entry, eye = int(reserve['seq']), int(reserve['entrySeq']), int(reserve['eye'])
            if seq != ((entry + 1) & 0xffffffff) or eye not in (0, 1) or eye != (seq & 1):
                errors.append(f'Invalid reserved frame {token}')
            if int(reserve['advances']) != 0 or any(int(x['advances']) != 1 or int(x['seq']) != seq for x in (world, release)):
                errors.append(f'Reservation not consumed exactly once {token}')
            depth_advance = int(depth['advances'])
            if depth_advance not in (0, 1) or int(depth['seq']) != (entry if depth_advance == 0 else seq) or int(depth['currentEye']) != ((entry & 1) if depth_advance == 0 else eye):
                errors.append(f'Invalid depth boundary identity {token}')
            if release['released'] != 'true' or int(release['worlds']) != 1 or int(release['depths']) != 1:
                errors.append(f'Unreleased or repeated native scopes {token}')
            if token not in audits:
                errors.append(f'Missing depth audit {token}')
                continue
            pos, audit = audits[token]
            audit_rows = rows[token]
            if pos <= records[-1][1] or int(audit['overflow']) or int(audit['suppression']) or not 0 < int(audit['rows']) <= 96 or len(audit_rows) != int(audit['rows']):
                errors.append(f'Incomplete/overflowed/mutating depth audit {token}')
            ids = [int(x['row']) for _, x in audit_rows]
            if ids != list(range(len(audit_rows))) or any(row_pos <= pos for row_pos, _ in audit_rows):
                errors.append(f'Bad depth row sequence {token}')
            draws = 0
            for _, row in audit_rows:
                required = ('technique', 'flags', 'utility', 'main', 'colors', 'resource', 'width', 'height', 'array', 'samples', 'format', 'view', 'depth', 'write', 'comparison', 'stencil', 'gs', 'vsBound', 'psBound', 'vs', 'ps', 'vsBytes', 'psBytes', 'kind', 'indexed', 'instanced', 'other')
                values = {k: int(row[k]) for k in required}
                if any(v < 0 for v in values.values()):
                    errors.append(f'Negative depth metadata {token}')
                kind = values['kind']
                count_keys = ('indexed', 'instanced', 'other')
                expected_count = 'indexed' if kind == 0 else 'instanced' if kind == 2 else 'other'
                count = sum(values[k] for k in count_keys)
                if kind > 5 or count <= 0 or values[expected_count] != count:
                    errors.append(f'Invalid depth draw counts {token}')
                draws += count
                identity = tuple(values[k] for k in required if k not in (*count_keys, 'resource'))
                if identity not in patterns:
                    patterns[identity] = dict(metadata={k: values[k] for k in required if k not in count_keys}, draws=0, sampleTokens=set())
                patterns[identity]['draws'] += count
                patterns[identity]['sampleTokens'].add(token)
            if draws != int(audit['draws']) or draws <= 0:
                errors.append(f'Depth draw partition mismatch {token}')
            if token in gpu:
                g = gpu[token]
                if any(g[k] != world[k] for k in ('seq', 'eye', 'phase', 'attempt')) or g['valid'] != '1':
                    errors.append(f'Early/GPU join mismatch {token}')
                coverage[f"{world['phase']}/{world['eye']}"] += 1
        if set(gpu) - set(events) or set(audits) - set(events) or set(rows) - set(audits):
            errors.append('Orphan GPU/depth/early records')
        for phase in range(4):
            for eye in range(2):
                if coverage[f'{phase}/{eye}'] < 3:
                    errors.append(f'Insufficient joined early samples {phase}/{eye}')
        pattern_rows = [dict(metadata=x['metadata'], draws=x['draws'], samples=len(x['sampleTokens'])) for x in patterns.values()]
        pattern_rows.sort(key=lambda x: -x['draws'])
    except (KeyError, ValueError, TypeError) as exc:
        errors.append(f'Malformed early record: {exc}')
        coverage, pattern_rows = {}, []
    return dict(schema=1, validEarlyEye=not errors, invalidReasons=errors, frameProfile=frame,
                joinedSamples=dict(coverage), depthPatterns=pattern_rows if not errors else [],
                depthSuppressionEnabled=False, diagnosticTimingsIncludeDepthAudit=True,
                limits='Reservation consumption and sampled bound draw state only. No depth reduction or compatible depth shader/consumer contract is certified. Diagnostic timestamps include audit CPU/scheduling overhead; use the separate untraced benchmark for savings.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('backend', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    report = early_report(args.input.read_text(encoding='utf-8-sig'), args.backend.read_text(encoding='utf-8-sig'))
    args.output.write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps({k: report[k] for k in ('validEarlyEye', 'invalidReasons', 'joinedSamples')}, indent=2))
    raise SystemExit(0 if report['validEarlyEye'] else 1)
