"""Matched native/V46 and V45/V46 scene-control comparisons, with coverage gates."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import statistics
from afw_engine_eye_report import fields, stats
from afw_render_isolation_report import isolation_report

WORK_KEYS=('worldCpuMs','iaVertices','iaPrimitives','vs','gs','ps','eligible','mono','confirmedMono')


def comparison(input_log, backend_log):
    errors=[]
    # Keep the first fault even when no benchmark phase began. A schedule restart
    # does not revoke a runtime failure.
    errors.extend(l.strip() for l in input_log.splitlines() if 'AFW EngineEye unexpected' in l)
    version2='AFW SceneEye V2 requested=1 ready=true' in input_log
    if not version2 and 'AFW SceneEye V1 requested=1 ready=true' not in input_log:
        errors.append('Scene controller not installed')
    if 'AFW SceneCompare V1 order=V45_scene_scene_V45' not in input_log:
        errors.append('Missing matched scene comparison schedule')
    primary=isolation_report(input_log,backend_log)
    primary['scope']='Native scene state controller plus unchanged V45 compute policies'
    primary['limits']='Native versus scene-controller GPU timing; shader-pair fallbacks, non-scene work and other compute/postprocessing remain. Does not establish a complete one-eye frame or theoretical maximum.'
    if not primary['validComparison']:errors.append('Invalid primary native/scene comparison')
    current=input_log.rsplit('AFW SceneCompare restart ',1)[-1]
    bounds={}
    for line in current.splitlines():
        if 'AFW SceneCompare phase=' in line:
            row=fields(line);p=int(row['phase'])
            if p in bounds:errors.append('Duplicate comparison boundary')
            bounds[p]=row
    if set(bounds)!=set(range(5)):errors.append('Incomplete comparison boundaries')
    if len({(s['attempt'],s['taggedVS'],s['taggedPS']) for s in bounds.values()})!=1:
        errors.append('Attempt or shader set changed during comparison')
    gpu=[fields(l) for l in backend_log.splitlines() if 'AFW Isolation gpu ' in l]
    published=[fields(l) for l in current.splitlines() if 'AFW EngineEye appGpu ' in l]
    serials=[int(s['serial']) for s in published]
    if any(a>=b for a,b in zip(serials,serials[1:])):errors.append('Duplicate or unordered GPU serial')
    scene=[fields(l) for l in input_log.splitlines() if 'AFW SceneEye sample ' in l]
    pipeline=[fields(l) for l in current.splitlines() if 'AFW EngineEye sample ' in l]
    compute={k:[fields(l) for l in current.splitlines() if f'AFW {k}Eye sample ' in l] for k in ('Deferred','Burley','Shadow')}
    blocks={}
    work_blocks={}
    for p in range(4):
        if p not in bounds or p+1 not in bounds:continue
        expected=p in (1,2)
        if bounds[p]['scene']!=str(expected).lower():errors.append(f'Block {p}: wrong scene mode')
        lo=int(bounds[p]['beginTickMs'])+100;hi=int(bounds[p+1]['beginTickMs'])-100
        if lo>=hi:errors.append('Unordered comparison boundaries')
        rows=[s for s in gpu if lo<=int(s['beginTickMs'])<hi]
        receipts=[s for s in published if lo<=int(s['beginTickMs'])<hi]
        if len(rows)<16:errors.append(f'Block {p}: fewer than 16 GPU samples')
        if Counter((s['beginTickMs'],float(s['totalMs'])) for s in rows)!=Counter((s['beginTickMs'],float(s['gpuMs'])) for s in receipts):
            errors.append(f'Block {p}: unverified GPU receipts')
        for s in rows:
            r,t,g=(float(s[k]) for k in ('renderMs','submitMs','totalMs'))
            if not all(math.isfinite(v) for v in (r,t,g)) or r<=0 or t<0 or abs(r+t-g)>.001:errors.append('Invalid GPU timestamp')
        work_blocks[str(p)]={}
        for eye in (0,1):
            draws=[s for s in pipeline if int(s['phase'])==20+p and int(s['eye'])==eye]
            if len(draws)<6 or any(s['candidate']!='true' or int(s['mono'])<=0 or s['mono']!=s['confirmedMono'] for s in draws):
                errors.append(f'Block {p}/{eye}: missing native mono draw confirmation')
            # V46's asynchronous pipeline receipt has no attempt field. Join
            # it to the synchronous scene receipt for the same frame/eye/phase;
            # that receipt carries the attempt. Do not infer it from log time.
            witnesses=[[r for r in scene if all(r.get(k)==s.get(k) for k in ('seq','eye','phase'))] for s in draws]
            if any(len(w)!=1 or w[0]['attempt']!=bounds[p]['attempt'] for w in witnesses) or any('attempt' in s and s['attempt']!=bounds[p]['attempt'] for s in draws):
                errors.append(f'Block {p}/{eye}: pipeline attempt mismatch')
            seqs=[s.get('seq') for s in draws]
            if None in seqs or len(seqs)!=len(set(seqs)):
                errors.append(f'Block {p}/{eye}: missing or duplicate pipeline sequence')
            work_blocks[str(p)][str(eye)]={}
            for k in WORK_KEYS:
                values=[float(s.get(k,'nan')) for s in draws]
                if any(not math.isfinite(v) or v<0 for v in values):
                    errors.append(f'Block {p}/{eye}: invalid pipeline metric {k}')
                work_blocks[str(p)][str(eye)][k]=stats([v for v in values if math.isfinite(v) and v>=0])
            for k, all_rows in compute.items():
                c=[s for s in all_rows if int(s['phase'])==20+p and int(s['eye'])==eye]
                if len(c)<6:errors.append(f'Block {p}/{eye}: missing {k} receipts')
                for s in c:
                    valid=s['attempt']==bounds[p]['attempt'] and s['ready']=='true' and s['candidate']=='true' and int(s['rejected'])==0 and int(s['taggedCS'])>0
                    if k=='Shadow':valid &= int(s['qualified'])==2 and int(s['seen'])==2 and int(s['skipped'])==1 and int(s['syncFallback'])==0
                    else:valid &= int(s['qualified'])>0 and s['qualified']==s['reduced']==s['seen'] and 0<int(s['issuedGroups'])<int(s['nativeGroups'])
                    if not valid:errors.append(f'Block {p}/{eye}: changed {k} policy')
        blocks[str(p)]={k:stats([float(s[k]) for s in rows if math.isfinite(float(s[k]))]) for k in ('renderMs','submitMs','totalMs')}
    # Check both accumulator phases in both eyes, including the native primary
    # controls. Merely installing a hook is not proof that it enclosed the work.
    primary_attempts=[fields(l)['attempt'] for l in input_log.splitlines() if 'AFW EngineEye phase=0 ' in l]
    primary_attempt=primary_attempts[-1] if primary_attempts else None
    coverage={}
    details={}
    native_details={}
    native_guard='native_regions=guarded' in input_log
    native_rows=[fields(l) for l in input_log.splitlines() if 'AFW NativeScene sample ' in l]
    native_keys=('pre','post','releasedPre','releasedPost','restoredPre','restoredPost')
    audit_bounds={}
    if version2:
        audit_current=input_log.rsplit('AFW SceneCoverage restart ',1)[-1]
        if 'AFW SceneCoverage V1 order=native_scene_scene_native' not in input_log:
            errors.append('Missing separate coverage audit schedule')
        for line in audit_current.splitlines():
            if 'AFW SceneCoverage phase=' in line:
                s=fields(line);p=int(s['phase'])
                if p in audit_bounds:errors.append('Duplicate coverage audit boundary')
                audit_bounds[p]=s
        if set(audit_bounds)!=set(range(5)):errors.append('Incomplete coverage audit')
        if len({(s['attempt'],s['taggedVS'],s['taggedPS']) for s in audit_bounds.values()})!=1:errors.append('Coverage audit changed shaders or attempt')
        for p in range(4):
            if p in audit_bounds and p+1 in audit_bounds:
                if int(audit_bounds[p]['beginTickMs'])>=int(audit_bounds[p+1]['beginTickMs']) or audit_bounds[p]['candidate']!=str(p in (1,2)).lower():
                    errors.append('Coverage audit has unordered boundaries or wrong mode')
        if 4 in bounds and 0 in audit_bounds and int(audit_bounds[0]['beginTickMs'])<int(bounds[4]['beginTickMs']):
            errors.append('Coverage audit overlaps benchmark')
    diagnostic=[fields(l) for l in input_log.splitlines() if 'AFW SceneCoverage sample ' in l]
    detail_keys=('outsideEligible','outsideMono','outsideConfirmed','bindingRepairs','stateFailures','entryLighting','entryEffect','entryWater','entrySky','lostLighting','lostEffect','lostWater','lostSky','lateSupported')
    for p in (0,1,2,3,20,21,22,23)+((40,41,42,43) if version2 else ()):
        expected_scene=p<4 or p in (21,22) or p>=40
        expected_mono=p in (1,2,21,22,41,42)
        attempt=primary_attempt if p<4 else audit_bounds.get(p-40,{}).get('attempt') if p>=40 else bounds.get(p-20,{}).get('attempt')
        for eye in (0,1):
            rows=[s for s in scene if int(s['phase'])==p and int(s['eye'])==eye and s['attempt']==attempt]
            if len(rows)<6:errors.append(f'Scene phase {p}/{eye}: insufficient receipts')
            if len({s['seq'] for s in rows})!=len(rows):errors.append('Duplicate scene receipt')
            for s in rows:
                valid=s['scene']==str(expected_scene).lower() and int(s['rejected'])==0
                if expected_scene:valid &= int(s['pre'])==1 and int(s['post'])==1 and int(s['qualified'])>0
                else:valid &= int(s['pre'])==int(s['post'])==int(s['flushes'])==0
                if expected_mono:valid &= 0<int(s['confirmed'])<=int(s['mono']) and int(s['transitions'])>0
                else:valid &= int(s['mono'])==int(s['confirmed'])==0
                if not valid:errors.append(f'Scene phase {p}/{eye}: scope/control mismatch')
            coverage[f'{p}/{eye}']={k:stats([int(s[k]) for s in rows]) for k in ('flushes','qualified','retained','mono','transitions','confirmed','indexed','instanced')}
            if native_guard:
                n=[s for s in native_rows if int(s['phase'])==p and int(s['eye'])==eye and s['attempt']==attempt]
                if Counter(s['seq'] for s in n)!=Counter(s['seq'] for s in rows):errors.append(f'Native regions {p}/{eye}: missing or duplicate receipt')
                for s in n:
                    v={k:int(s.get(k,'-1')) for k in native_keys}
                    valid=all(x>=0 for x in v.values()) and s['scene']==str(expected_scene).lower()
                    valid &= v['releasedPre']<=v['pre']==v['restoredPre'] and v['releasedPost']<=v['post']==v['restoredPost']
                    if not expected_mono:valid &= v['releasedPre']==v['releasedPost']==0
                    if not expected_scene:valid &= sum(v.values())==0
                    if not valid:errors.append(f'Native regions {p}/{eye}: state restoration mismatch')
                native_details[f'{p}/{eye}']={k:stats([int(s.get(k,'-1')) for s in n]) for k in native_keys}
            if version2:
                d=[s for s in diagnostic if int(s['phase'])==p and int(s['eye'])==eye and s['attempt']==attempt]
                if Counter(s['seq'] for s in d)!=Counter(s['seq'] for s in rows):errors.append(f'Coverage detail {p}/{eye}: missing or duplicate receipt')
                for s in d:
                    values={k:int(s.get(k,'-1')) for k in detail_keys}
                    valid=all(v>=0 for v in values.values()) and values['stateFailures']==0
                    valid &= s['scene']==str(expected_scene).lower() and s['candidate']==str(p in (1,2,20,21,22,23,41,42)).lower()
                    valid &= values['outsideConfirmed']==values['outsideMono']<=values['outsideEligible']
                    if expected_mono:valid &= values['outsideEligible']==values['outsideMono']
                    else:valid &= values['outsideMono']==0
                    if not expected_scene:valid &= values['outsideEligible']==0
                    for family in ('Lighting','Effect','Water','Sky'):valid &= values['lost'+family]<=values['entry'+family]
                    if p<40:valid &= sum(values[k] for k in detail_keys if k.startswith(('entry','lost','late')))==0
                    if not valid:errors.append(f'Coverage detail {p}/{eye}: state or route mismatch')
                details[f'{p}/{eye}']={k:stats([int(s.get(k,'-1')) for s in d]) for k in detail_keys}
    result=None
    work_result=None
    if not errors:
        result={}
        for k in ('renderMs','submitMs','totalMs'):
            old=statistics.mean(blocks[str(p)][k]['mean'] for p in (0,3))
            new=statistics.mean(blocks[str(p)][k]['mean'] for p in (1,2))
            result[k]=dict(v45=old,scene=new,savedMs=old-new,savedPercent=100*(old-new)/old)
        # Equal phase AND eye weights: the sparse pipeline sampler can return
        # different numbers of receipts for each eye. Expose work regressions
        # even when the complete timing comparison itself is valid.
        work_result={}
        for k in WORK_KEYS:
            old=statistics.mean(work_blocks[str(p)][str(e)][k]['mean'] for p in (0,3) for e in (0,1))
            new=statistics.mean(work_blocks[str(p)][str(e)][k]['mean'] for p in (1,2) for e in (0,1))
            work_result[k]=dict(v45=old,scene=new,change=new-old,changePercent=100*(new-old)/old if old else None)
    return dict(schema=3,sceneVersion=2 if version2 else 1,validComparison=not errors,invalidReasons=sorted(set(errors)),primary=primary,matchedComparison=result,matchedWork=work_result,blocks=blocks,workBlocks=work_blocks,coverage=coverage,coverageDetails=details,nativeRegionDetails=native_details,
                limits='Requires a stationary matched view. Counts describe native state flushes and their first observed indexed draw, not all objects or pixels. Unsupported pairs and non-scene work remain native. No full-frame one-eye claim or theoretical ceiling; AFW generation remains off.')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input_log',type=Path);p.add_argument('backend_log',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=comparison(a.input_log.read_text(encoding='utf-8-sig',errors='replace'),a.backend_log.read_text(encoding='utf-8-sig',errors='replace'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps({k:r[k] for k in ('validComparison','invalidReasons','matchedComparison')}))
