"""V76 retained rendering costs, sampled separately from performance averages."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
from afw_runtime_profile_report import fields,stats
from afw_performance_compare_report import report as comparison
from afw_submission_diagnostics_report import report as diagnostics
from afw_repair_comparison_report import repair_report

RENDER_STAGES=('game_depth','game_shadow_masks','game_light_projection','game_world',
 'game_first_person','game_water','game_deferred','game_burley','game_shadow_raymarch')
ALL=('render','pacing')+RENDER_STAGES
EXTRA=('game_other_compute','game_final','game_transfers','game_native_capture')

def report(input_log,backend_log,minimum=64):
    world='layout=V92-NCSSCN' in backend_log
    six_phase=world or 'layout=V90-NDQQDN' in backend_log
    groups=({'native':(0,5),'copied':(1,4),'shared':(2,3)} if world else
        {'native':(0,5),'dense':(1,4),'queued':(2,3)} if six_phase else {'native':(0,3),'afw':(1,2)})
    phase_count=6 if six_phase else 4
    baseline=(repair_report(input_log,backend_log,minimum,world=world) if six_phase else
        comparison(input_log,backend_log,minimum))
    diagnostic=diagnostics(backend_log)
    errors=[];frames={};stages=defaultdict(dict);timing=set();rows=defaultdict(list)
    if not baseline['validComparison']:errors.append('Paired performance comparison invalid')
    if not diagnostic['validDiagnostics']:errors.append('Submission diagnostics invalid')
    if baseline['build'] not in ('V76','V79'):errors.append('Wrong render-pass build')
    render_stages=RENDER_STAGES+EXTRA if baseline['build']=='V79' else RENDER_STAGES
    if 'stage=game_draws ' in backend_log:render_stages+=('game_draws',)
    all_stages=('render','pacing')+render_stages
    try:
        for line in backend_log.splitlines():
            if not any(x in line for x in ('AFW Work frame ','AFW Compare frame ','AFW Work render stage ')):continue
            f=fields(line);key=(int(f['phase']),int(f['seq']),int(f['eye']))
            if 'AFW Compare frame ' in line:timing.add(key)
            elif 'AFW Work frame ' in line:
                if key in frames:errors.append('Duplicate work frame')
                if f['valid']=='1':frames[key]=f
            else:
                if f['stage'] in stages[key]:errors.append('Duplicate render stage')
                stages[key][f['stage']]=f
        if set(stages)!=set(frames):errors.append('Render stage identities differ')
        if set(stages)&timing:errors.append('Render stages contaminated timing sample')
        for key,f in frames.items():
            ss=stages.get(key,{})
            if set(ss)!=set(all_stages):errors.append('Missing or unknown render stage');continue
            if f.get('excludedFromTiming')!='1':errors.append('Render stages not excluded')
            render,total,pacing=(float(f[x]) for x in ('renderMs','totalMs','pacingMs'))
            vals={s:{m:float(ss[s][m]) for m in ('exclusiveMs','inclusiveMs','cpuExclusiveMs','cpuInclusiveMs')} for s in all_stages}
            if not all(math.isfinite(v) and v>=0 for v in [render,total,pacing]+[v for m in vals.values() for v in m.values()]):
                errors.append('Invalid render timing');continue
            if not 0<=pacing<render<=total<200:errors.append('Invalid render endpoints')
            if abs(sum(v['exclusiveMs'] for v in vals.values())-render)>.0001:errors.append('Render stage sum mismatch')
            if abs(vals['render']['inclusiveMs']-render)>.0001:errors.append('Render container mismatch')
            if abs(vals['pacing']['inclusiveMs']-pacing)>.0001:errors.append('Render pacing mismatch')
            if abs(sum(v['cpuExclusiveMs'] for v in vals.values())-vals['render']['cpuInclusiveMs'])>.0001:errors.append('CPU render stage sum mismatch')
            for s,v in vals.items():
                if v['exclusiveMs']>v['inclusiveMs']+.00001 or v['cpuExclusiveMs']>v['cpuInclusiveMs']+.00001:errors.append('Invalid render nesting')
                calls=int(ss[s]['calls'])
                if calls<0 or (s in render_stages and calls==0 and any(v.values())):errors.append('Invalid render calls')
            if any(int(ss[s]['calls'])!=1 for s in ('game_world','game_depth')):errors.append('Missing depth/world scope')
            rows[key[0]].append(dict(eye=key[2],stages=vals,calls={s:int(ss[s]['calls']) for s in all_stages}))
        if set(rows)!=set(range(phase_count)):errors.append('Missing render phase')
        if any({r['eye'] for r in rows[p]}!={0,1} for p in range(phase_count) if p not in groups['native']):errors.append('Missing render eye')
    except (KeyError,ValueError,TypeError,OverflowError) as ex:errors.append('Malformed render attribution: '+str(ex))
    def summarize(rr):
        return dict(samples=len(rr),stages={s:dict(
            observedSamples=sum(r['calls'][s]>0 for r in rr),calls=stats([r['calls'][s] for r in rr]),
            **{m:stats([r['stages'][s][m] for r in rr]) for m in ('exclusiveMs','inclusiveMs','cpuExclusiveMs','cpuInclusiveMs')}) for s in all_stages})
    return dict(schema=1,validAttribution=not errors,invalidReasons=sorted(set(errors)),phaseGroups=groups,
        phases={str(p):summarize(rr) for p,rr in rows.items() if rr},
        modes={m:summarize([r for p in pp for r in rows[p]]) for m,pp in groups.items() if all(rows[p] for p in pp)},
        limits='Separate work-counter frames, not performance averages. Inclusive scopes overlap children; exclusive scopes plus pacing sum to rendering. Unobserved shaders are unknown, not zero cost. GPU elapsed spans include possible scheduling/queue gaps; CPU time cannot be subtracted to infer idle.')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(dict(validAttribution=r['validAttribution'],invalidReasons=r['invalidReasons'])))
    raise SystemExit(0 if r['validAttribution'] else 1)
