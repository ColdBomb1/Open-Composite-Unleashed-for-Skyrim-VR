"""Validate coarse whole-frame diagnostics separately from untraced savings."""
import argparse
import json
import math
from pathlib import Path
import statistics

from afw_engine_eye_report import fields, stats
from afw_scene_eye_report import comparison

STAGES = ('outside_world', 'other_world', 'qualified_lighting_helpers',
          'retained_indexed_helpers', 'utility_geometry', 'compute_dispatch',
          'final_copy', 'tonemap', 'fog', 'other_final', 'after_world',
          'before_world', 'depth_prepass', 'shadow_masks', 'light_projection',
          'first_person', 'water_effects')
FINE_STAGES = STAGES[2:10]
OPTIONAL_STAGES = ('shadow_masks', 'light_projection', 'first_person', 'water_effects')


def frame_report(source, backend, *, depth_trial=False, vegetation_trial=False):
    matched_world = depth_trial or vegetation_trial
    native_timer = 'timestamps=native_player_timer' in source
    benchmark = comparison(source, backend)
    errors = [] if benchmark['validComparison'] else ['Untraced comparisons invalid']
    if depth_trial and 'AFW DepthEye V1 ready=true' not in source:
        errors.append('Matched depth trial not ready')
    if vegetation_trial and 'AFW VegetationEye V1 ready=true' not in source:
        errors.append('Matched vegetation trial not ready')
    if vegetation_trial and depth_trial:
        errors.append('Conflicting diagnostic treatments')
    errors += [line for line in source.splitlines() if 'AFW FrameScope failure ' in line
               or 'AFW EngineEye unexpected' in line]
    if 'AFW FrameScope V1 requested=1 ready=true' not in source:
        errors.append('Frame boundary hooks not ready')
    current = source.rsplit('AFW Attribution restart ', 1)[-1]
    boundaries = {}
    for line in current.splitlines():
        if 'AFW Attribution phase=' in line:
            row = fields(line)
            phase = int(row['phase'])
            if phase in boundaries:
                errors.append('Duplicate diagnostic boundary')
            boundaries[phase] = row
    if set(boundaries) != set(range(5)):
        errors.append('Incomplete frame diagnostic sequence')
    attempt = boundaries.get(0, {}).get('attempt', '-1')
    if len({tuple(r.get(k) for k in ('attempt', 'taggedVS', 'taggedPS', 'epoch'))
            for r in boundaries.values()}) != 1:
        errors.append('Diagnostic shader set or attempt changed')
    for phase, row in boundaries.items():
        if row.get('frame_scope') != '1' or row['candidate'] != str(phase < 4 if matched_world else phase in (1, 2)).lower():
            errors.append('Wrong frame diagnostic policy')
        if phase and phase-1 in boundaries:
            if any(int(row.get(k, '-1')) <= int(boundaries[phase-1].get(k, '-1')) for k in (('token', 'beginTickMs') if native_timer else ('seq', 'beginTickMs'))):
                errors.append('Unordered diagnostic boundaries')
    preceding = [fields(line) for line in source.splitlines() if 'AFW SceneCoverage phase=4 ' in line]
    if not preceding or int(boundaries.get(0, {}).get('beginTickMs', '-1')) < int(preceding[-1]['beginTickMs']):
        errors.append('Frame diagnostics overlap preceding measurement')

    def records(text, marker):
        grouped = {}
        for line in text.splitlines():
            if marker not in line:
                continue
            row = fields(line)
            if row.get('attempt') != attempt:
                continue
            key = int(row['seq'])
            if key in grouped:
                errors.append('Duplicate '+marker.strip()+' receipt')
            grouped[key] = row
        return grouped

    gpu_text = source if native_timer else backend
    frames = records(gpu_text, 'AFW Attribution frame ')
    receipts = records(source, 'AFW FrameScope sample ')
    starts = [fields(line) for line in current.splitlines() if 'AFW FrameScope start ' in line]
    start_boundaries = {r.get('start', 'player_view') for r in receipts.values()}
    if len(start_boundaries) > 1 or not start_boundaries <= {'player_view', 'depth_prepass'}:
        errors.append('Mixed or unknown trace start boundaries')
    if 'start_status=V2' in source or 'start_status=V3' in source:
        if any('start' not in r for r in receipts.values()):
            errors.append('Missing accepted start boundary')
        quotas = [fields(line) for line in current.splitlines() if 'AFW FrameScope starts ' in line]
        if len(quotas) != 4 or {r.get('phase') for r in quotas} != {'0', '1', '2', '3'}:
            errors.append('Incomplete trace start summary')
        for r in quotas:
            if r.get('attempt') != attempt or any(int(r.get(k, '0')) < 3 for k in ('left', 'right')):
                errors.append('Insufficient accepted trace starts')
            for eye, key in enumerate(('left', 'right')):
                count = sum(s.get('phase') == r.get('phase') and s.get('eye') == str(eye) for s in receipts.values())
                if int(r.get(key, '-1')) != count:
                    errors.append('Accepted starts do not match frame receipts')
    if native_timer:
        owned = False
        acquisitions = 0
        # Ownership can span a shader/readiness restart. Validate its complete
        # lifetime, while sample/phase joins use only the completed attempt.
        for line in source.splitlines():
            if 'AFW FrameScope sample ' in line and not owned:
                errors.append('Native frame receipt outside timing ownership')
            if 'AFW FrameScope owner ' not in line:
                continue
            row = fields(line)
            if row.get('acquired') == '1' and row.get('automatic_timer') == '0' and not owned:
                owned = True
                acquisitions += 1
            elif row.get('released') == 'true' and row.get('native_timer_open') == 'false' and owned:
                owned = False
            else:
                errors.append('Invalid native timer ownership transition')
        if owned or not acquisitions or 'exclusive_owner=1' not in source:
            errors.append('Native timer ownership not acquired and released')
    draws = records(source, 'AFW Attribution draws ')
    compute = {kind: records(source, f'AFW {kind}Eye sample ') for kind in ('Deferred', 'Burley', 'Shadow')}
    # Other schedules may reuse an attempt number; frame receipts are joined
    # by sequence, and their trace flag and phase are checked below.
    stage_rows = {}
    for line in gpu_text.splitlines():
        if 'AFW Attribution stage ' in line:
            row = fields(line)
            if row.get('attempt') != attempt:
                continue
            group = stage_rows.setdefault(int(row['seq']), {})
            if row['stage'] in group:
                errors.append('Duplicate stage receipt')
            group[row['stage']] = row
    if set(frames) != set(receipts) or set(frames) != set(draws) or set(frames) != set(stage_rows):
        errors.append('Missing or orphan frame receipts')
    groups = {(p, e): [] for p in range(4) for e in range(2)}
    for seq, row in frames.items():
        phase, eye = int(row['phase']), int(row['eye'])
        receipt, draw = receipts.get(seq, {}), draws.get(seq, {})
        if (phase, eye) not in groups:
            errors.append('Invalid frame phase or eye')
            continue
        candidate = True if matched_world else phase in (1, 2)
        if any(w.get(k) != row[k] for w in (receipt, draw) for k in ('phase', 'eye', 'attempt')):
            errors.append('Frame/eye/attempt join mismatch')
        if receipt.get('valid') != 'true' or receipt.get('confirmed') != 'true' or receipt.get('worlds') != '1':
            errors.append('World boundary not confirmed')
        eligible, mono, confirmed = (int(draw.get(k, '-1')) for k in ('eligible', 'mono', 'confirmedMono'))
        if eligible <= 0 or (candidate and not 0 < mono == confirmed <= eligible) or (not candidate and (mono or confirmed)):
            errors.append('Diagnostic native/mono draw mismatch')
        for kind, data in compute.items():
            r = data.get(seq, {})
            valid = (r.get('trace') == 'true' and r.get('eye') == str(eye)
                     and r.get('phase') == str(60+phase) and r.get('ready') == 'true'
                     and r.get('candidate') == str(candidate).lower() and r.get('rejected') == '0'
                     and int(r.get('taggedCS', '0')) > 0)
            if kind == 'Shadow':
                valid &= all(r.get(k) == v for k, v in dict(seen='2', qualified='2', left='1', right='1',
                             skipped=str(int(candidate)), syncFallback='0').items())
            else:
                qualified, seen, reduced = (int(r.get(k, '-1')) for k in ('qualified', 'seen', 'reduced'))
                native, issued = (int(r.get(k, '-1')) for k in ('nativeGroups', 'issuedGroups'))
                valid &= qualified > 0 and qualified == seen and (reduced == qualified and 0 < issued < native if candidate
                                                                  else reduced == 0 and issued == native and native > 0)
            if not valid:
                errors.append(kind+' policy receipt missing or inconsistent')
        b, end = boundaries.get(phase, {}), boundaries.get(phase+1, {})
        order_key = 'token' if native_timer else 'seq'
        ordinal = int(row.get(order_key, '-1'))
        if not int(b.get(order_key, '-1')) <= ordinal < int(end.get(order_key, '-1')):
            errors.append('Stale frame outside phase boundaries')
        if native_timer and (row.get('token') != receipt.get('token') or row.get('bounds') != 'player_view' or receipt.get('start') != 'player_view'):
            errors.append('Native interval/token mismatch')
        if row.get('coarse') != '1' or row['valid'] != '1' or not 0 < int(row['markers']) <= 8192:
            errors.append('Invalid coarse GPU trace')
        detail = stage_rows.get(seq, {})
        if set(detail) != set(STAGES):
            errors.append('Incomplete stage partition')
            continue
        values = {k: float(detail[k]['gpuMs']) for k in STAGES}
        calls = {k: int(detail[k]['calls']) for k in STAGES}
        render = float(row['renderMs'])
        if (any(not math.isfinite(v) or v < 0 for v in (*values.values(), render)) or render <= 0
                or any(c < 0 for c in calls.values()) or abs(sum(values.values())-render) > .0001):
            errors.append('Invalid or overlapping GPU intervals')
        if any(calls[k] != 1 for k in ('before_world', 'depth_prepass', 'other_world', 'after_world')):
            errors.append('Required frame boundaries were not reached exactly once')
        if any(calls[k] or values[k] for k in FINE_STAGES):
            errors.append('Fine-grained instrumentation contaminated coarse pass')
        if any(not calls[k] and values[k] for k in OPTIONAL_STAGES):
            errors.append('Time attributed to an unentered stage')
        groups[phase, eye].append(dict(values, renderMs=render, calls=calls))
    summaries = {}
    for (phase, eye), rows in groups.items():
        if len(rows) < 3:
            errors.append(f'Phase {phase} eye {eye}: fewer than three complete traces')
        summaries[f'{phase}/{eye}'] = {k: stats([r[k] for r in rows]) for k in (*STAGES, 'renderMs')}
    scopes = None
    if not errors:
        scopes = {}
        for key in (*STAGES, 'renderMs'):
            item = {}
            arms = ((('stereoDepth', (0, 3)), ('singleDepth', (1, 2))) if depth_trial else
                    (('stereoVegetation', (0, 3)), ('singleVegetation', (1, 2))) if vegetation_trial else
                    (('native', (0, 3)), ('scene', (1, 2))))
            for name, phases in arms:
                count = sum(r['calls'].get(key, 0) for p in phases for e in (0, 1) for r in groups[p, e])
                value = statistics.mean(summaries[f'{p}/{e}'][key]['mean'] for p in phases for e in (0, 1))
                item[name+'DiagnosticMs'] = None if key in OPTIONAL_STAGES and not count else value
                item[name+'Calls'] = count
            scopes[key] = item
    return dict(schema=1, validFrameProfile=not errors, invalidReasons=sorted(set(errors)), attempt=attempt,
                diagnosticTreatment='depth_only_world_scene_in_both_arms' if depth_trial else 'vegetation_only_world_scene_in_both_arms' if vegetation_trial else 'native_vs_scene',
                benchmark=benchmark, diagnosticScopes=scopes, samples=summaries,
                startDiagnostics=starts, startBoundaries=sorted(start_boundaries),
                diagnosticInterval='native_player_view_entry_to_return' if native_timer else 'compositor_begin_to_first_submit',
                theoreticalLimitEstablished=False,
                limits='Sparse exclusive GPU intervals include marker and scheduling overhead and may include GPU idle time. Their named diagnostic interval is distinct from untraced benchmark timing. They prioritize future work, not achievable savings. Hooks preserve native calls; unobserved optional stages have unknown cost. The untraced benchmark measures gross savings with AFW preparation/generation off.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input_log', type=Path)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = frame_report(args.input_log.read_text(encoding='utf-8-sig', errors='replace'),
                          args.backend_log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: result[k] for k in ('validFrameProfile', 'invalidReasons', 'diagnosticScopes')}, indent=2))
