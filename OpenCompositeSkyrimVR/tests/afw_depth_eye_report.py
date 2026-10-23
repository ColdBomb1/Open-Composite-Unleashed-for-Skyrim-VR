"""Validate V54's matched depth experiment; world policy is identical in both arms."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from afw_engine_eye_report import fields
from afw_frame_scope_report import frame_report


def depth_report(source, backend):
    frame = frame_report(source, backend, depth_trial=True)
    errors = [] if frame['validFrameProfile'] else ['Frame profile or untraced comparisons invalid']
    if ('AFW DepthEye V1 ready=true' not in source or 'AFW EarlyEye V1 ready=true' not in source
            or 'AFW EarlyDepth hooks ready=true' not in source):
        errors.append('Depth/early hooks unavailable')
    current = source.rsplit('AFW Attribution restart ', 1)[-1]
    events, samples, gpu = defaultdict(list), {}, {}
    coverage = Counter()
    work = {arm: {family: [0, 0] for family in ('utility', 'trees')} for arm in ('stereoDepth', 'singleDepth')}
    try:
        for pos, line in enumerate(current.splitlines()):
            row = fields(line)
            if 'AFW EarlyEye ' in line and any(f'AFW EarlyEye {name} ' in line for name in ('reserve', 'depth', 'world', 'release')):
                events[int(row['token'])].append((line.split('AFW EarlyEye ', 1)[1].split()[0], pos, row))
            elif 'AFW DepthEye sample ' in line:
                token = int(row['token'])
                if token in samples:
                    errors.append('Duplicate depth sample')
                samples[token] = pos, row
            elif 'AFW Attribution frame ' in line and row.get('attempt') == str(frame['attempt']):
                token = int(row['token'])
                if token in gpu:
                    errors.append('Duplicate GPU token')
                gpu[token] = row
            elif 'AFW EarlyDepth row ' in line or 'AFW EarlyDepth sample ' in line:
                errors.append('Full depth audit contaminated matched timing')
        for token, records in events.items():
            if [r[0] for r in records] != ['reserve', 'depth', 'world', 'release']:
                errors.append('Incomplete/unordered early lifecycle')
                continue
            reserve, depth, world, release = [r[2] for r in records]
            same = ('token', 'entrySeq', 'eye', 'phase', 'attempt')
            if any(r.get('valid') != 'true' or any(r.get(k) != reserve[k] for k in same) for r in (reserve, depth, world, release)):
                errors.append('Early identity/policy mismatch')
            seq, entry, eye, phase = (int(reserve[k]) for k in ('seq', 'entrySeq', 'eye', 'phase'))
            if seq != ((entry+1)&0xffffffff) or eye != (seq&1) or phase not in range(4):
                errors.append('Wrong reserved identity')
            if reserve['advances'] != '0' or any(r['seq'] != str(seq) or r['advances'] != '1' for r in (world, release)):
                errors.append('Wrong reservation consumption')
            advance = int(depth['advances'])
            if advance not in (0, 1) or int(depth['seq']) != (entry if advance == 0 else seq) or int(depth['currentEye']) != (entry&1 if advance == 0 else eye):
                errors.append('Wrong early depth identity')
            if any(release.get(k) != v for k, v in dict(released='true', worlds='1', depths='1').items()):
                errors.append('Wrong release or native boundary counts')
            if token not in samples:
                errors.append('Missing depth sample')
                continue
            pos, sample = samples[token]
            if pos <= records[-1][1] or any(sample[k] != world[k] for k in ('token', 'seq', 'eye', 'phase', 'attempt')):
                errors.append('Depth sample lifecycle join mismatch')
            if any(sample.get(k) != v for k, v in dict(scopes='1', rejected='0', failures='0', stateFailures='0', restored='true').items()):
                errors.append('Rejected/leaking/failed depth scope')
            q, mono, utility, trees, retained, indexed, instanced, flushes, transitions, shaders = (
                int(sample[k]) for k in ('qualified', 'mono', 'utility', 'trees', 'retained', 'indexed', 'instanced', 'flushes', 'transitions', 'shaders'))
            candidate = phase in (1, 2)
            for family,key in (('utility','utilityIndexWork'),('trees','treeIndexWork')):
                elements=int(sample[key])
                if elements <= 0:errors.append('Missing actual D3D index/instance work')
                if token in gpu:
                    value=work['singleDepth' if candidate else 'stereoDepth'][family]
                    value[0]+=elements;value[1]+=int(sample[family])
            if (sample['candidate'] != str(candidate).lower() or min(utility, trees, retained, flushes, shaders) <= 0
                    or q != utility+trees or min(q, mono, indexed, instanced, transitions) < 0):
                errors.append('Missing family coverage or wrong depth policy')
            if (candidate and (mono != q or indexed+instanced != mono or not indexed or not instanced or transitions < 2 or transitions%2)
                    or not candidate and (mono or indexed or instanced or transitions)):
                errors.append('Depth native/mono draw mismatch')
            if token in gpu:
                g = gpu[token]
                if any(g[k] != world[k] for k in ('token', 'seq', 'eye', 'phase', 'attempt')) or g['valid'] != '1':
                    errors.append('Depth/GPU identity mismatch')
                coverage[f'{phase}/{eye}'] += 1
        if set(gpu)-set(events) or set(samples) != set(events):
            errors.append('Orphan depth/early/GPU receipt')
        for phase in range(4):
            for eye in range(2):
                if coverage[f'{phase}/{eye}'] < 3:
                    errors.append(f'Insufficient joined samples {phase}/{eye}')
    except (KeyError, TypeError, ValueError) as exc:
        errors.append(f'Malformed depth record: {exc}')
    costs = None
    work_ratios = {}
    if not errors:
        for family in ('utility','trees'):
            before=work['stereoDepth'][family];after=work['singleDepth'][family]
            ratio=(after[0]/after[1])/(before[0]/before[1])
            work_ratios[family]=dict(stereoIndexWork=before[0],singleIndexWork=after[0],stereoDraws=before[1],singleDraws=after[1],perDrawRatio=ratio,
                                     totalWorkRatio=after[0]/before[0],drawCountRatio=after[1]/before[1])
            # Same stationary scene, balanced eyes and mirrored arms. Catch a
            # mono flag that failed to remove the native stereo instance count.
            if not .35 < ratio < .65:errors.append(f'{family}: actual submitted work did not approach half')
    if not errors:
        costs = {}
        for name in ('depth_prepass', 'other_world', 'light_projection', 'shadow_masks'):
            r = frame['diagnosticScopes'][name]
            before, after = r['stereoDepthDiagnosticMs'], r['singleDepthDiagnosticMs']
            costs[name] = dict(stereoDepthMs=before, singleDepthMs=after,
                               savedMs=before-after if before is not None and after is not None else None)
    return dict(schema=1, validDepthTrial=not errors, invalidReasons=sorted(set(errors)), frameProfile=frame,
                joinedSamples=dict(coverage), matchedStageCosts=costs, depthSuppressionEnabled=True,
                issuedIndexWork=work_ratios,
                totalSubmittedWorkReduced=bool(work_ratios) and all(v['totalWorkRatio']<1 for v in work_ratios.values()),
                limits='Matched world-scene policy; only qualified Utility/DistantTree main depth is reduced. Sparse native GPU intervals include markers, state qualification and possible scheduling gaps. Gross primary savings still exclude this depth treatment. No net AFW gain, theoretical ceiling, production fallback, or visual correctness is certified by these logs.')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('input', type=Path)
    p.add_argument('backend', type=Path)
    p.add_argument('--output', type=Path, required=True)
    a = p.parse_args()
    r = depth_report(a.input.read_text(encoding='utf-8-sig'), a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r, indent=2)+'\n')
    print(json.dumps({k: r[k] for k in ('validDepthTrial', 'invalidReasons', 'joinedSamples', 'matchedStageCosts')}, indent=2))
    raise SystemExit(0 if r['validDepthTrial'] else 1)
