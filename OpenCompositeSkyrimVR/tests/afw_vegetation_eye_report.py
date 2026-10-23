"""Validate V55 grass/tree world reduction with native stereo depth preserved."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import statistics
from afw_engine_eye_report import fields
from afw_frame_scope_report import frame_report


def vegetation_report(source, backend):
    frame = frame_report(source, backend, vegetation_trial=True)
    errors = [] if frame['validFrameProfile'] else ['Frame profile or untraced comparisons invalid']
    if 'depth=stereo world=scene_all_phases vegetation=ABBA build=V55' not in source:
        errors.append('Wrong vegetation/depth experiment policy')
    if 'AFW DepthEye V1 ready=true' in source or 'AFW EarlyDepth row ' in source:
        errors.append('Depth reduction or full audit active')
    current = source.rsplit('AFW Attribution restart ', 1)[-1]
    gpu, receipts = {}, {}
    groups = defaultdict(list)
    try:
        for line in current.splitlines():
            row = fields(line)
            if row.get('attempt') != str(frame['attempt']):
                continue
            if 'AFW Attribution frame ' in line:
                seq = int(row['seq'])
                if seq in gpu:
                    errors.append('Duplicate GPU sequence')
                gpu[seq] = row
            elif 'AFW VegetationEye sample ' in line and 60 <= int(row['phase']) < 64:
                key = int(row['seq']), int(row['family'])
                if key in receipts:
                    errors.append('Duplicate vegetation receipt')
                receipts[key] = row
        if set(receipts) != {(seq, family) for seq in gpu for family in (32, 64)}:
            errors.append('Missing or orphan vegetation/GPU receipt')
        for (seq, family), row in receipts.items():
            g = gpu.get(seq, {})
            phase, eye = int(row['phase'])-60, int(row['eye'])
            if phase not in range(4) or eye not in (0, 1) or family not in (32, 64):
                errors.append('Invalid vegetation phase, eye or family')
                continue
            candidate = phase in (1, 2)
            if (any(row[k] != g.get(k) for k in ('token', 'eye', 'attempt')) or g.get('phase') != str(phase)
                    or g.get('valid') != '1'):
                errors.append('Vegetation/GPU identity mismatch')
            if any(row.get(k) != v for k, v in dict(candidate=str(candidate).lower(), scene='true', failures='0', restored='true').items()):
                errors.append('Vegetation scope/state/policy failure')
            draws, mono, work, indexed, instanced, shaders = (int(row[k]) for k in ('draws', 'mono', 'indexWork', 'indexed', 'instanced', 'shaders'))
            if min(draws, work, instanced, shaders) <= 0 or indexed < 0 or indexed+instanced != draws or mono != (draws if candidate else 0):
                errors.append('Missing actual vegetation draw/instance coverage')
            groups[family, phase, eye].append((draws, work))
        for family in (32, 64):
            for phase in range(4):
                for eye in range(2):
                    if len(groups[family, phase, eye]) < 3:
                        errors.append(f'Insufficient vegetation samples {family}/{phase}/{eye}')
    except (KeyError, TypeError, ValueError) as exc:
        errors.append(f'Malformed vegetation receipt: {exc}')
    work = {}
    if not errors:
        for family in (32, 64):
            arms = {}
            for name, phases in (('stereo', (0, 3)), ('single', (1, 2))):
                arms[name] = [statistics.mean(statistics.mean(v[index] for v in groups[family, p, e]) for p in phases for e in (0, 1)) for index in (0, 1)]
            a, b = arms['stereo'], arms['single']
            work[str(family)] = dict(stereoDraws=a[0], singleDraws=b[0], stereoIndexWork=a[1], singleIndexWork=b[1],
                                     drawRatio=b[0]/a[0], totalWorkRatio=b[1]/a[1], perDrawRatio=(b[1]/b[0])/(a[1]/a[0]))
            # Require TOTAL work reduction, not just less work per draw. V54
            # exposed visibility feedback which defeated the latter criterion.
            if not .8 < b[0]/a[0] < 1.2:
                errors.append(f'{family}: draw coverage changed between arms')
            if not .35 < b[1]/a[1] < .65:
                errors.append(f'{family}: total submitted work did not approach half')
    costs = None
    if not errors:
        costs = {}
        for name in ('other_world', 'depth_prepass', 'light_projection'):
            r = frame['diagnosticScopes'][name]
            before, after = r['stereoVegetationDiagnosticMs'], r['singleVegetationDiagnosticMs']
            costs[name] = dict(stereoVegetationMs=before, singleVegetationMs=after, savedMs=before-after)
    return dict(schema=1, validVegetationTrial=not errors, invalidReasons=sorted(set(errors)), frameProfile=frame,
                submittedWork=work, matchedStageCosts=costs,
                limits='Gross rendering only; AFW generation/preparation remain off. Depth remains stereo. Sparse matched timings include instrumentation and scheduling overhead. No visual correctness, theoretical ceiling, or net AFW performance claim.')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('input', type=Path)
    p.add_argument('backend', type=Path)
    p.add_argument('--output', type=Path, required=True)
    a = p.parse_args()
    r = vegetation_report(a.input.read_text(encoding='utf-8-sig'), a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r, indent=2)+'\n')
    print(json.dumps({k:r[k] for k in ('validVegetationTrial','invalidReasons','submittedWork','matchedStageCosts')}, indent=2))
    raise SystemExit(0 if r['validVegetationTrial'] else 1)
