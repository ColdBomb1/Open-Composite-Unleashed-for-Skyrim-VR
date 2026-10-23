"""Rank observed retained scopes without treating diagnostic timing as savings."""
import argparse
import json
import math
import statistics
from pathlib import Path
from afw_engine_eye_report import fields, stats
from afw_render_isolation_report import isolation_report
from afw_shadow_eye_report import shadow_validation
from afw_compute_attribution_report import compute_report

STAGES = ('outside_world', 'other_world', 'qualified_lighting_helpers',
          'retained_indexed_helpers', 'utility_geometry', 'compute_dispatch',
          'final_copy', 'tonemap', 'fog', 'other_final')


def attribution_report(input_log, backend_log):
    v3 = 'AFW ComputeAttribution V1 requested=1' in input_log
    v2 = v3 or 'AFW Attribution V2:' in input_log
    names = (*STAGES, 'after_world') if v2 else STAGES
    benchmark = isolation_report(input_log, backend_log)
    errors = [] if benchmark['validComparison'] else ['Primary isolation benchmark invalid']
    current = input_log.rsplit('AFW Attribution restart ', 1)[-1]
    boundaries = {int(f['phase']): f for line in current.splitlines()
                  if 'AFW Attribution phase=' in line for f in [fields(line)]}
    if set(boundaries) != set(range(5)):
        errors.append('Incomplete attribution ABBA')
    attempt = int(boundaries.get(0, {}).get('attempt', -1))
    if 'AFW Attribution observer lost' in input_log:
        errors.append('Attribution observer subscription lost')
    if any(int(b['attempt']) != attempt for b in boundaries.values()):
        errors.append('Mixed attribution attempts')
    for phase, b in boundaries.items():
        if (b['candidate'] == 'true') != (phase in (1, 2)):
            errors.append('Wrong attribution candidate selection')
    primary_end = [int(fields(line)['beginTickMs']) for line in input_log.splitlines()
                   if 'AFW EngineEye phase=4 ' in line]
    if not primary_end or int(boundaries.get(0, {}).get('beginTickMs', -1)) < primary_end[-1]:
        errors.append('Detailed timing overlaps primary benchmark')
    if 'AFW Attribution hooks ready=true' not in input_log:
        errors.append('Attribution boundary hooks not ready')
    frames, stages, calls = {}, {}, {}
    draws = {int(f['seq']): f for line in input_log.splitlines()
             if 'AFW Attribution draws ' in line for f in [fields(line)] if int(f['attempt']) == attempt}
    for line in backend_log.splitlines():
        if 'AFW Attribution frame ' in line:
            f = fields(line)
            if int(f['attempt']) == attempt:
                key = int(f['seq'])
                if key in frames:
                    errors.append('Duplicate frame sequence')
                frames[key] = f
        elif 'AFW Attribution stage ' in line:
            f = fields(line)
            if int(f['attempt']) == attempt:
                group = stages.setdefault(int(f['seq']), {})
                if f['stage'] in group:
                    errors.append('Duplicate stage')
                group[f['stage']] = float(f['gpuMs'])
                if 'calls' in f:
                    calls.setdefault(int(f['seq']), {})[f['stage']] = int(f['calls'])
    groups = {(phase, eye): [] for phase in range(4) for eye in range(2)}
    for seq, f in frames.items():
        phase, eye = int(f['phase']), int(f['eye'])
        receipt = draws.get(seq, {})
        eligible, mono, confirmed = (int(receipt.get(k, -1)) for k in ('eligible', 'mono', 'confirmedMono'))
        if (receipt.get('eye') != f['eye'] or receipt.get('phase') != f['phase'] or
                eligible <= 0 or (phase in (1, 2) and not eligible == mono == confirmed) or
                (phase not in (1, 2) and (mono != 0 or confirmed != 0))):
            errors.append('Attribution draw receipts missing or inconsistent')
        stage = stages.get(seq, {})
        render = float(f['renderMs'])
        if v2 and (set(calls.get(seq, {})) != set(names) or any(n < 0 for n in calls.get(seq, {}).values())):
            errors.append('Missing or invalid stage callback counts')
        if f['valid'] != '1' or set(stage) != set(names) or not 0 < int(f['markers']) <= 8192:
            errors.append('Invalid, incomplete, or overflowed trace')
            continue
        if any(not math.isfinite(v) or v < 0 for v in [render, *stage.values()]) or abs(sum(stage.values())-render) > .0001 or render <= 0:
            errors.append('Stage durations do not partition render duration')
            continue
        if (phase, eye) not in groups or phase not in boundaries or phase+1 not in boundaries:
            errors.append('Frame outside attribution phases')
            continue
        # Sequence bounds avoid millisecond collisions at adjacent frames.
        if not int(boundaries[phase]['seq']) <= seq < int(boundaries[phase+1]['seq']):
            errors.append('Stale frame or wrong phase')
            continue
        groups[phase, eye].append(dict(stage, renderMs=render))
    summaries = {}
    for (phase, eye), group in groups.items():
        if len(group) < 3:
            errors.append(f'Phase {phase} eye {eye}: fewer than 3 complete traces')
        summaries[f'{phase}:{eye}'] = {key: stats([g[key] for g in group]) for key in (*names, 'renderMs')}
    compute = compute_report(input_log, backend_log, attempt, frames, stages, calls)
    if compute:
        errors.extend(compute['invalidReasons'])
    shadow=shadow_validation(input_log,trace=True,frames=frames,attempt=attempt)
    if shadow:
        errors.extend(shadow['invalidReasons'])
    comparison = None
    if not errors:
        comparison = {}
        for key in (*names, 'renderMs'):
            a = statistics.mean(summaries[f'{p}:{e}'][key]['mean'] for p in (0, 3) for e in (0, 1))
            b = statistics.mean(summaries[f'{p}:{e}'][key]['mean'] for p in (1, 2) for e in (0, 1))
            observed = lambda phases: sum(calls.get(seq, {}).get(key, 0) for seq, f in frames.items() if int(f['phase']) in phases)
            comparison[key] = {'nativeDiagnosticMs': a, 'singleEyeDiagnosticMs': b}
            if v2 and key not in ('renderMs', 'outside_world', 'other_world', 'after_world'):
                comparison[key]['nativeEntries'] = observed((0, 3))
                comparison[key]['singleEyeEntries'] = observed((1, 2))
                if not comparison[key]['nativeEntries']: comparison[key]['nativeDiagnosticMs'] = None
                if not comparison[key]['singleEyeEntries']: comparison[key]['singleEyeDiagnosticMs'] = None
    return {'validAttribution': not errors, 'invalidReasons': sorted(set(errors)),
            'attempt': attempt, 'benchmark': benchmark, 'diagnosticScopes': comparison,
            'computeShaders': compute,
            'shadowValidation': shadow,
            'sampleGroups': summaries, 'theoreticalLimitEstablished': False,
            'schema': 3 if v3 else 2 if v2 else 1,
            'coverageWarnings': [] if v2 else ['Legacy trace lacks persistent observer health and callback counts; zero stage times do not certify absent cost.'],
            'limits': 'Sparse exclusive GPU scope intervals include timestamp/observer overhead and GPU scheduling effects. Use for prioritization, not achievable savings. Utility includes all observed Utility geometry, not certified depth only. Outside-world is unclassified work before the world marker (and, in V1, after it too); V2 after-world is the residual after world return. Other-world is also unclassified; unobserved instancing, shader families, shared work and postprocessing are not individually resolved. Compute under a named final pass is counted only in compute, not twice. Confirm any optimization in the separate untraced benchmark.'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input_log', type=Path)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    result = attribution_report(args.input_log.read_text(errors='replace'), args.backend_log.read_text(errors='replace'))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: result[k] for k in ('validAttribution', 'invalidReasons', 'diagnosticScopes')}))
