"""Partition existing diagnostic compute intervals by bound shader identity."""
import math
import re
import statistics
from afw_engine_eye_report import fields


def compute_report(input_log, backend_log, attempt, frames, stages, calls):
    if 'AFW ComputeAttribution V1 requested=1' not in input_log:
        return None
    errors=[]
    if 'AFW ComputeAttribution V1 requested=1 ready=true' not in input_log:
        errors.append('Per-shader compute instrumentation not ready')
    catalog={}
    for line in input_log.splitlines():
        if 'AFW ComputeShader ' not in line:
            continue
        # Catalog tokens can contain shader paths, namespaces, comma-separated
        # thread dimensions and semicolon-separated bindings. The numeric-only
        # legacy parser would silently truncate these while leaving timings valid.
        f=dict(re.findall(r'\b(\w+)=(\S+)',line)); key=int(f['id'])
        if key in catalog or not 0<key<512:
            errors.append('Duplicate or invalid compute catalog identity')
        catalog[key]=f
    rows={}
    for line in backend_log.splitlines():
        if 'AFW Attribution compute ' not in line:
            continue
        f=fields(line)
        if int(f['attempt'])!=attempt:
            continue
        seq,key=int(f['seq']),int(f['shader'])
        group=rows.setdefault(seq,{})
        if seq not in frames:
            errors.append('Compute receipt has no matching trace frame')
        if key in group:
            errors.append('Duplicate per-shader compute receipt')
        if not 0<=key<512 or (key and key not in catalog):
            errors.append('Unresolved compute shader identity')
        ms,n=float(f['gpuMs']),int(f['calls'])
        if not math.isfinite(ms) or ms<0 or n<0 or (ms>0 and n==0):
            errors.append('Invalid per-shader duration or count')
        group[key]={'ms':ms,'calls':n}
    for seq in frames:
        group=rows.get(seq,{})
        if 0 not in group:
            errors.append('Missing explicit unknown compute bucket')
        total=sum(r['ms'] for r in group.values())
        if abs(total-stages.get(seq,{}).get('compute_dispatch',-1))>0.00001:
            errors.append('Per-shader durations do not partition compute interval')
        if sum(r['calls'] for r in group.values())!=calls.get(seq,{}).get('compute_dispatch',-1):
            errors.append('Per-shader dispatch counts do not match compute interval')
    groups={(p,e):[seq for seq,f in frames.items() if int(f['phase'])==p and int(f['eye'])==e]
            for p in range(4) for e in range(2)}
    if any(not seqs for seqs in groups.values()):
        errors.append('Missing compute frame coverage for an eye/block')
    shaders=[]
    if not errors:
        ids=set(key for group in rows.values() for key in group)
        for key in sorted(ids):
            result={'shader':key,'metadata':catalog.get(key,{'label':'unknown','bindings':'unknown'})}
            for arm,phases in (('native',(0,3)),('singleEye',(1,2))):
                counts=sum(rows[seq].get(key,{}).get('calls',0) for p in phases for e in (0,1) for seq in groups[p,e])
                # Equal eye/block weighting. Absent shaders contribute zero;
                # averaging only frames where a shader runs would inflate cost.
                duration=statistics.mean(statistics.mean(rows[seq].get(key,{}).get('ms',0)
                    for seq in groups[p,e]) for p in phases for e in (0,1))
                result[arm+'DiagnosticMs']=duration if counts or key==0 else None
                result[arm+'Entries']=counts
            shaders.append(result)
        shaders.sort(key=lambda s:s['singleEyeDiagnosticMs'] or 0,reverse=True)
    return {'valid':not errors,'invalidReasons':sorted(set(errors)),'catalogSize':len(catalog),
            'shaders':shaders,
            'limits':'Reuses exclusive compute timestamps; includes dispatch-policy and instrumentation/scheduling effects. Shader IDs are per-process COM identities, not source-file names or optimization qualifications. Fingerprints are search aids only. Declared resource bindings do not prove live resource identity or eye-local dependencies. Unknown work remains explicitly timed; unobserved work outside the compute subscriber is still outside this breakdown. Missing shaders contribute zero per frame; arm means are equally weighted by eye and block.'}
