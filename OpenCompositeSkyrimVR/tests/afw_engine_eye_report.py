"""Summarize the bounded engine-eye ABBA run without inventing GPU samples."""
import argparse
import json
import re
import statistics
from pathlib import Path

def fields(line):
    return dict(re.findall(r'(\w+)=([\w.+-]+)', line))

def stats(values):
    return None if not values else {'samples': len(values), 'mean': statistics.mean(values),
        'median': statistics.median(values), 'min': min(values), 'max': max(values)}

def summarize(text):
    phases, gpu, samples = {}, {}, []
    errors = []
    restarts = []
    for line in text.splitlines():
        if 'AFW EngineEye profile restart ' in line:
            restarts.append(line)
            phases, gpu, samples = {}, {}, []
            # Runtime draw failures remain fatal across attempts. Measurement
            # interruptions may restart; never mix their phase/GPU samples.
            errors = [e for e in errors if 'AFW EngineEye unexpected' in e]
        elif 'AFW EngineEye phase=' in line:
            f = fields(line)
            phases[int(f['phase'])] = f
        elif 'AFW EngineEye appGpu ' in line:
            f = fields(line)
            gpu[int(f['serial'])] = f
        elif 'AFW EngineEye sample ' in line:
            samples.append(fields(line))
        elif 'AFW EngineEye profile aborted' in line or 'AFW EngineEye unexpected' in line:
            errors.append(line)
    if not all(p in phases for p in range(5)):
        errors.append('Incomplete ABBA phase boundaries')
    if len({(p.get('taggedVS'), p.get('taggedPS')) for p in phases.values()}) > 1:
        errors.append('Supported shader set changed during measurement; rerun after shader compilation')
    result = {}
    for phase in range(4):
        gpu_values = []
        if phase in phases and phase+1 in phases:
            low = int(phases[phase]['beginTickMs']) + 100
            high = int(phases[phase+1]['beginTickMs']) - 100
            gpu_values = [float(g['gpuMs']) for g in gpu.values() if low <= int(g['beginTickMs']) < high]
        if len(gpu_values) < 16:
            errors.append(f'Phase {phase}: fewer than 16 app GPU samples after transition exclusion')
        per_eye = {}
        for eye in range(2):
            group = [s for s in samples if int(s['phase']) == phase and int(s['eye']) == eye]
            if len(group) < 6:
                errors.append(f'Phase {phase}, eye {eye}: fewer than 6 pipeline samples')
            candidate = phase in (1, 2)
            for s in group:
                if int(s['eligible']) == 0:
                    errors.append(f'Phase {phase}, eye {eye}: no eligible draws')
                if candidate and (int(s['mono']) == 0 or int(s['confirmedMono']) != int(s['mono'])):
                    errors.append(f'Phase {phase}, eye {eye}: engine mono draw not confirmed')
                if not candidate and (int(s['mono']) or int(s['confirmedMono'])):
                    errors.append(f'Phase {phase}: baseline contains engine mono draws')
            per_eye[str(eye)] = {key: stats([float(s[key]) for s in group]) for key in
                ('worldCpuMs', 'iaVertices', 'iaPrimitives', 'vs', 'gs', 'ps', 'eligible', 'mono', 'confirmedMono')}
        result[str(phase)] = {'candidate': phase in (1, 2), 'appGpuMs': stats(gpu_values), 'eyes': per_eye}
    comparison = None
    if not errors:
        # Equal phase weights preserve the ABBA ordering despite asynchronous
        # timing returning a different number of samples in each block.
        baseline = statistics.mean(result[str(p)]['appGpuMs']['mean'] for p in (0, 3))
        candidate = statistics.mean(result[str(p)]['appGpuMs']['mean'] for p in (1, 2))
        comparison = {'baselineAFWAppGpuMs': baseline, 'engineAFWAppGpuMs': candidate,
            'savedMs': baseline-candidate, 'savedPercent': 100*(baseline-candidate)/baseline}
    return {'validComparison': not errors, 'invalidReasons': sorted(set(errors)), 'comparison': comparison,
        'discardedAttempts': len(restarts), 'restartReasons': restarts,
        'phases': result, 'limits': 'Requires a stationary matched view. App GPU is the existing OC timer; pipeline counts cover Main_RenderWorld. No AFW-off baseline in this run. First/last 100 ms of each block excluded.'}

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = summarize(args.log.read_text(encoding='utf-8-sig', errors='replace'))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: result[k] for k in ('validComparison', 'invalidReasons', 'comparison')}))
