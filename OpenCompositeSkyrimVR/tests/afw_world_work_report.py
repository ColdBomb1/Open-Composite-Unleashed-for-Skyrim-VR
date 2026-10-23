"""Validate V56 world census alongside separate fine GPU attribution frames."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import statistics
from afw_engine_eye_report import fields
from afw_attribution_report import attribution_report
from afw_scene_eye_report import comparison


def census_report(source, backend, attempt):
    errors = []
    lease_errors = []
    # V56 ORed its helper-entry flag into qualified/mono. Scene-owned helpers
    # also run in native phases, so neither field establishes a mono lease.
    # Preserve this failure; the independent issued-work inventory can still
    # be validated without inventing corrected lease values.
    legacy_labels = 'AFW WorldWork V1 ready=true' in source
    if not any(f'AFW WorldWork V{v} ready=true capacity=2048 scope=world_draws' in source for v in (1,2)) or 'vegetation=V55 fourth=native_scene_scene_native timing=separate_frames' not in source:
        errors.append('Missing census policy/readiness')
    current = source.rsplit('AFW Attribution restart ', 1)[-1]
    frames, samples, rows = {}, {}, defaultdict(dict)
    witnesses, boundaries = {}, {}
    groups = {(p,e): [] for p in range(4) for e in range(2)}
    metadata, by_frame = {}, defaultdict(lambda: defaultdict(lambda: defaultdict(int)))
    counts = ('draws','indexWork','vertexWork','unknown','small')
    identity = ('vs','ps','vsBytes','psBytes','vsBound','psBound','gs','kind','utility','technique',
                'target','depthTarget','targets','colors','width','height','format','samples','mip','view',
                'depth','write','comparison','stencil','blend','writeMasks','viewportCount','viewportX',
                'viewportY','viewportWidth','viewportHeight','viewports','scissorCount','scissorEnabled','scissors','topology')
    try:
        for line in backend.splitlines():
            if 'AFW Attribution frame ' not in line:
                continue
            r = fields(line)
            if int(r['attempt']) != attempt:
                continue
            seq = int(r['seq'])
            if seq in frames:
                errors.append('Duplicate GPU frame')
            frames[seq] = r
        for line in current.splitlines():
            if 'AFW Attribution phase=' in line:
                r=fields(line)
                if int(r['attempt'])==attempt:boundaries[int(r['phase'])]=int(r['seq'])
            if 'AFW SceneEye sample ' in line:
                r=fields(line)
                if 60<=int(r['phase'])<64 and int(r['attempt'])==attempt:
                    r['phase']=str(int(r['phase'])-60)
                    seq=int(r['seq'])
                    if seq in witnesses:errors.append('Duplicate scene witness')
                    witnesses[seq]=r
            if 'AFW WorldWork sample ' not in line and 'AFW WorldWork row ' not in line:
                continue
            r = fields(line)
            if int(r['attempt']) != attempt:
                continue
            seq = int(r['seq'])
            if 'AFW WorldWork sample ' in line:
                if seq in samples:
                    errors.append('Duplicate world census sample')
                samples[seq] = r
            else:
                row = int(r['row'])
                if row in rows[seq]:
                    errors.append('Duplicate census row')
                rows[seq][row] = r
        if not frames or not samples or set(rows) != set(samples):
            errors.append('Missing/orphan census rows or absent fine GPU frames')
        if set(frames)&set(samples):
            errors.append('Census contaminated fine GPU timing frame')
        if set(boundaries)!=set(range(5)):
            errors.append('Incomplete census phase boundaries')
        for seq, s in samples.items():
            g = witnesses.get(seq, {})
            phase, eye = int(s['phase']), int(s['eye'])
            if phase not in range(4) or eye not in (0,1):
                errors.append('Invalid census phase/eye')
                continue
            groups[phase,eye].append(seq)
            candidate = phase in (1,2)
            if any(s[k] != g.get(k) for k in ('eye','phase','attempt','candidate','scene')) or s.get('identity')!='true' or s.get('trace')!='false':
                errors.append('Census/controller identity or policy mismatch')
            if phase not in boundaries or phase+1 not in boundaries or not boundaries[phase]<=seq<boundaries[phase+1]:
                errors.append('Census outside declared phase')
            if s['candidate'] != str(candidate).lower() or s['scene'] != 'true' or s['restored'] != 'true':
                errors.append('Wrong census rendering policy or leaked scope')
            if int(s['overflow']) or int(s['unknownShaders']) or int(s['shaders']) <= 0:
                errors.append('Overflow, missing shader identity, or missing creation observation')
            n, draws = int(s['rows']), int(s['draws'])
            if not 0 < n <= 2048 or draws < n or set(rows[seq]) != set(range(n)):
                errors.append('Incomplete census row coverage')
            total = unknown_shaders = 0
            for r in rows[seq].values():
                values = {k:int(r[k]) for k in counts}
                first,last,kind = int(r['first']),int(r['last']),int(r['kind'])
                if min(values.values()) < 0 or values['draws'] <= 0 or not 1 <= first <= last <= draws or values['small'] > values['draws']:
                    errors.append('Invalid row count/ordering')
                if not 0 <= kind <= 5 or (kind >= 4 and (values['unknown'] != values['draws'] or values['indexWork'] or values['vertexWork'] or values['small'])) or (kind < 4 and values['unknown']):
                    errors.append('Indirect work invented or direct work marked unknown')
                if (kind in (0,2) and values['vertexWork']) or (kind in (1,3) and values['indexWork']):
                    errors.append('Wrong direct work domain')
                mono,qualified,stereo = (int(r[k]) for k in ('mono','qualified','stereo'))
                if any(int(r[k]) not in (0,1) for k in ('mono','qualified','stereo','scene','utility','vsBound','psBound','gs')):
                    errors.append('Invalid state flag')
                if mono and (not qualified or stereo or not candidate):
                    lease_errors.append('Inconsistent actual mono state')
                for k in ('viewportX','viewportY','viewportWidth','viewportHeight'):
                    if not math.isfinite(float(r[k])):
                        errors.append('Invalid viewport')
                total += values['draws']
                unknown_shaders += values['draws'] * int(any(int(r[k+'Bound']) and not int(r[k]) for k in ('vs','ps')))
                key = tuple(r[k] for k in identity)
                metadata[key] = {k:r[k] for k in identity}
                for k in counts:
                    by_frame[seq][key][k] += values[k]
                if not legacy_labels:
                    by_frame[seq][key]['monoDraws'] += values['draws'] * mono
                by_frame[seq][key]['stereoDraws'] += values['draws'] * stereo
                by_frame[seq][key]['sceneDraws'] += values['draws'] * int(r['scene'])
            if total != draws or unknown_shaders != int(s['unknownShaders']):
                errors.append('Rows do not partition observed draw/shader counts')
        if any(len(v) < 3 for v in groups.values()):
            errors.append('Insufficient census samples per phase/eye')
        if len({(s['shaders'],s['epoch']) for s in samples.values()}) != 1:
            errors.append('Shader/discovery set changed within census')
    except (ValueError, KeyError, TypeError) as exc:
        errors.append(f'Malformed census: {exc}')
    ranking = []
    if not errors and (legacy_labels or not lease_errors):
        for key, m in metadata.items():
            entry = dict(metadata=m)
            for name, phases in (('native',(0,3)),('singleEye',(1,2))):
                entry[name] = {k:statistics.mean(statistics.mean(by_frame[seq][key][k] for seq in groups[p,e])
                                                for p in phases for e in (0,1))
                               for k in (*counts,'stereoDraws','sceneDraws', *(() if legacy_labels else ('monoDraws',)))}
                if legacy_labels:
                    entry[name]['monoDraws'] = None
            ranking.append(entry)
        ranking.sort(key=lambda r:r['singleEye']['indexWork']+r['singleEye']['vertexWork'],reverse=True)
    if legacy_labels:
        lease_errors.append('V1 helper-scope labels cannot establish AFW qualification or mono leases')
    return dict(validCensus=not errors and not lease_errors, invalidReasons=sorted(set(errors+lease_errors)),
                validIssuedWork=not errors, issuedWorkInvalidReasons=sorted(set(errors)),
                validLeaseLabels=not lease_errors, leaseInvalidReasons=sorted(set(lease_errors)), frames=len(samples),
                groups={f'{p}/{e}':len(v) for (p,e),v in groups.items()}, drawPatterns=ranking,
                limits='Separate census frames, disjoint from fine GPU timing, joined to synchronous controller identity and phase bounds. Observed public draws inside native world only, with bounded entry discovery; not proof of every driver call. Direct work is submitted index/vertex count, not unique geometry, pixels, or GPU time. Indirect work is unknown. Small draws are not necessarily fullscreen. Resource/view pointers and fingerprints are identities only; they do not authorize suppression or prove eye-local dependencies. Means include absent patterns as zero and weight eye/phase equally.')


def world_work_report(source, backend):
    scene = comparison(source, backend)
    timing = attribution_report(source, backend)
    census = census_report(source, backend, timing['attempt'])
    errors = []
    if not scene['validComparison']:
        errors.append('Invalid primary/matched/coverage comparison')
    if not timing.get('computeShaders') or not timing['computeShaders'].get('valid'):
        errors.append('Missing/invalid per-shader compute partition')
    if not timing['validAttribution']:
        errors.append('Invalid fine attribution')
    errors.extend(census['invalidReasons'])
    return dict(schema=1,validWorldWork=not errors,invalidReasons=sorted(set(errors)),benchmark=scene,
                attribution=timing,census=census,optimizationAdded=False,
                limits='V55 rendering policies preserved. Separate diagnostics add overhead; no incremental optimization, net AFW gain, visual correctness or theoretical ceiling is established.')


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=world_work_report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n')
    print(json.dumps({k:r[k] for k in ('validWorldWork','invalidReasons')},indent=2))
    raise SystemExit(0 if r['validWorldWork'] else 1)
