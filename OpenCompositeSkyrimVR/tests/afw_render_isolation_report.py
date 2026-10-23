"""Attribute native-stereo/engine-eye render cost without calling it a full-eye limit."""
import argparse
import json
import statistics
from afw_shadow_eye_report import shadow_validation
from pathlib import Path
from afw_engine_eye_report import fields, stats, summarize


def deferred_validation(input_log):
    if 'AFW DeferredEye V1 requested=1' not in input_log:
        return None
    errors = []
    if 'AFW DeferredEye V1 requested=1 ready=true' not in input_log:
        errors.append('DeferredEye policy was not ready')
    if 'AFW DeferredEye policy lost' in input_log or 'AFW DeferredEye installation failed' in input_log:
        errors.append('DeferredEye policy failed; comparison is invalid')
    current = input_log.rsplit('AFW EngineEye profile restart ', 1)[-1]
    samples = [fields(line) for line in current.splitlines() if 'AFW DeferredEye sample ' in line]
    samples = [s for s in samples if s.get('trace') == 'false' and int(s['phase']) < 4]
    groups = {}
    for phase in range(4):
        for eye in range(2):
            group = [s for s in samples if int(s['phase']) == phase and int(s['eye']) == eye]
            name = f'{phase}/{eye}'
            if len(group) < 6:
                errors.append(f'DeferredEye phase/eye {name}: fewer than six receipts')
            for s in group:
                if s['ready'] != 'true' or not int(s['taggedCS']) or not int(s['qualified']) or int(s['rejected']):
                    errors.append(f'DeferredEye phase/eye {name}: missing or rejected deferred dispatch')
                native, issued = int(s['nativeGroups']), int(s['issuedGroups'])
                if phase in (1, 2):
                    if int(s['reduced']) != int(s['qualified']) or not (0 < issued < native):
                        errors.append(f'DeferredEye phase/eye {name}: reduction not confirmed')
                elif int(s['reduced']) or issued != native:
                    errors.append(f'DeferredEye phase/eye {name}: baseline dispatch changed')
            groups[name] = {key: stats([int(s[key]) for s in group]) for key in
                            ('qualified', 'reduced', 'nativeGroups', 'issuedGroups')}
    return {'valid': not errors, 'invalidReasons': sorted(set(errors)), 'groups': groups,
            'limits': 'Receipts confirm launched groups, not pixel invocations. The GPU guard retains full pixel processing when resolution constants differ. This is a combined Lighting + deferred comparison; incremental savings require matched conditions.'}


def burley_validation(input_log):
    if 'AFW BurleyEye V1 requested=1' not in input_log:
        return None
    errors=[]
    if 'AFW BurleyEye V1 requested=1 ready=true' not in input_log:
        errors.append('BurleyEye policy not ready')
    if 'AFW DeferredEye policy lost' in input_log or 'AFW DeferredEye installation failed' in input_log:
        errors.append('Shared compute policy failed')
    current=input_log.rsplit('AFW EngineEye profile restart ',1)[-1]
    rows=[fields(line) for line in current.splitlines() if 'AFW BurleyEye sample ' in line]
    rows=[s for s in rows if s.get('trace')=='false' and int(s['phase'])<4]
    groups={}
    for phase in range(4):
        for eye in range(2):
            group=[s for s in rows if int(s['phase'])==phase and int(s['eye'])==eye]
            positive=[s for s in group if int(s['qualified'])>0]
            name=f'{phase}/{eye}'
            if len(positive)<6:
                errors.append(f'BurleyEye phase/eye {name}: fewer than six qualified receipts')
            for s in group:
                q,n,g=int(s['qualified']),int(s['nativeGroups']),int(s['issuedGroups'])
                if s['ready']!='true' or int(s['rejected']) or int(s['seen'])!=q:
                    errors.append(f'BurleyEye phase/eye {name}: failed qualification')
                if q and not int(s['taggedCS']):
                    errors.append(f'BurleyEye phase/eye {name}: untagged shader')
                if phase in (1,2):
                    if int(s['reduced'])!=q or (q and not 0<g<n):
                        errors.append(f'BurleyEye phase/eye {name}: missing reduction')
                elif int(s['reduced']) or g!=n:
                    errors.append(f'BurleyEye phase/eye {name}: baseline altered')
                if not q and (n or g):
                    errors.append(f'BurleyEye phase/eye {name}: groups without a dispatch')
            groups[name]={'receipts':len(group),'qualifiedReceipts':len(positive),
                          'nativeGroups':stats([int(s['nativeGroups']) for s in positive]),
                          'issuedGroups':stats([int(s['issuedGroups']) for s in positive])}
    return {'valid':not errors,'invalidReasons':sorted(set(errors)),'groups':groups,
            'limits':'Full copy-back and partner color passthrough retained. GPU guard may retain full diffusion. Baseline includes the same Burley eye-boundary correction as candidate. No isolated Burley GPU cost or final AFW gain is inferred.'}


def isolation_report(input_log, backend_log):
    validation = summarize(input_log)
    errors = list(validation['invalidReasons'])
    deferred = deferred_validation(input_log)
    if deferred:
        errors.extend(deferred['invalidReasons'])
    burley=burley_validation(input_log)
    if burley:
        errors.extend(burley['invalidReasons'])
    shadow=shadow_validation(input_log)
    if shadow:
        errors.extend(shadow['invalidReasons'])
    if 'measurement mode=render_isolation baseline=native_stereo preparation=0 warp=0' not in input_log:
        errors.append('Input did not confirm isolated native baseline')
    if 'AFW/ASW providers OFF, preparation OFF, generation OFF' not in backend_log:
        errors.append('Backend did not confirm reconstruction disabled')
    if 'AFW: submitted current eye' in backend_log or 'COMPOSITED generation=' in backend_log:
        errors.append('Reconstruction executed in isolation run')
    current = input_log.rsplit('AFW EngineEye profile restart ', 1)[-1]
    boundaries = {int(f['phase']): int(f['beginTickMs']) for line in current.splitlines()
                  if 'AFW EngineEye phase=' in line for f in [fields(line)]}
    samples = [fields(line) for line in backend_log.splitlines() if 'AFW Isolation gpu ' in line]
    phases = {}
    for phase in range(4):
        group = []
        if phase in boundaries and phase+1 in boundaries:
            group = [s for s in samples if boundaries[phase]+100 <= int(s['beginTickMs']) < boundaries[phase+1]-100]
        if len(group) < 16:
            errors.append(f'Phase {phase}: fewer than 16 GPU stage samples')
        if any(float(s['renderMs']) <= 0 or float(s['submitMs']) < 0 or
               abs(float(s['renderMs'])+float(s['submitMs'])-float(s['totalMs'])) > .001 for s in group):
            errors.append(f'Phase {phase}: invalid render/submission timestamps')
        phases[str(phase)] = {key: stats([float(s[key]) for s in group]) for key in ('renderMs', 'submitMs', 'totalMs')}
    comparison = None
    if not errors:
        comparison = {}
        for key in ('renderMs', 'submitMs', 'totalMs'):
            a = statistics.mean(phases[str(p)][key]['mean'] for p in (0, 3))
            b = statistics.mean(phases[str(p)][key]['mean'] for p in (1, 2))
            comparison[key] = {'nativeStereo': a, 'qualifiedSingleEye': b, 'saved': a-b,
                               'savedPercent': 100*(a-b)/a if a else 0}
    return {'validComparison': not errors, 'invalidReasons': sorted(set(errors)),
            'comparison': comparison, 'phases': phases, 'drawValidation': validation,
            'deferredValidation': deferred,
            'burleyValidation': burley,
            'shadowValidation': shadow,
            'theoreticalLimitEstablished': False,
            'remainingWork': ['Utility depth', 'unqualified shader families', 'object instancing and indirect draws',
                              'compute and postprocessing', 'shared scene/shadow preparation'],
            'limits': 'Render timestamps end at first eye Submit, before compositor copies and blanking. Requires matching stationary views. Measures qualified Lighting helper savings'+(' plus guarded deferred dispatch reduction' if deferred else '')+(' plus guarded Burley diffusion reduction' if burley else '')+' with reconstruction absent; does not certify complete second-eye elimination.'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input_log', type=Path)
    parser.add_argument('backend_log', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    result = isolation_report(args.input_log.read_text(encoding='utf-8-sig', errors='replace'),
                              args.backend_log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: result[k] for k in ('validComparison', 'invalidReasons', 'comparison', 'theoreticalLimitEstablished')}))
