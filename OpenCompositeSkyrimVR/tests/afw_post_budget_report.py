"""V123 remaining post chain: command costs and potential producer/consumer reads.

Diagnostic intervals include marker/queue overhead. They are not GPU busy time
or a savings forecast. Reflection/bindings do not prove actual pixel reads;
constant values, DrawAuto, deferred command-list contents, VS/GS reads, clear
resource identities and Copy*1 APIs are not fully represented. No liveness or
whole-single-eye-pipeline claim is made. Rank each key once; state variants
share its cost. Native reference performance excludes all instrumented pairs.
"""
from collections import Counter,defaultdict
import argparse,json,math
from pathlib import Path
from afw_finished_compare_report import fields,stats
from afw_render_only_report import report as render_report
from afw_post_draw_report import parse as parse_states,STAGES

NAMES={**STAGES,28:'game_final'}
MODES=('ordinary_native','render_only_blank','render_only_solid')
WANTED={n for n in range(1,513) if n>=129 and n<=480 and n%64 in (32,1)}

def flag(value):
    if value not in ('0','1','false','true'):raise ValueError('invalid boolean')
    return value in ('1','true')

def report(backend,inp,minimum=200):
    base=render_report(backend,inp,minimum);reasons=list(base['reasons'])
    frames={};events=defaultdict(list);exclusions={};summary=[]
    objects={};draws={};resources={};copies={};compute={};compute_bindings=[]
    draw_summary=[];copy_summary=[];synthetic=[]
    try:
        for line in backend.splitlines():
            f=fields(line)
            if 'AFW PostExclude V123 ' in line:
                r={k:int(f[k]) for k in ('seq','eye','phase','mode','ordinal')}
                if r['seq'] in exclusions:raise ValueError('duplicate exclusion')
                exclusions[r['seq']]=r
        for line in inp.splitlines():
            f=fields(line)
            if 'AFW PostFrame V123 ' in line:
                r={k:int(f[k]) for k in ('seq','eye','phase','mode','ordinal','reason','events')}
                r.update({k:float(f[k]) for k in ('totalMs','exclusiveMs','unattributedMs')})
                r.update(valid=flag(f['valid']),disjoint=flag(f['disjoint']))
                if r['seq'] in frames:raise ValueError('duplicate post frame')
                frames[r['seq']]=r
            elif 'AFW PostCost V123 ' in line:
                r={k:int(f[k]) for k in ('seq','event','stage','id','parent')}
                r.update({k:float(f[k]) for k in ('inclusiveMs','exclusiveMs')});events[r['seq']].append(r)
            elif 'AFW PostAudit V123 complete=' in line:summary.append({k:int(v) for k,v in f.items()})
            elif 'AFW DrawObject V84 ' in line:
                key=int(f['id'])
                if key in objects:raise ValueError('duplicate draw object')
                objects[key]=f
            elif 'AFW DrawCall V84 ' in line:
                r={k:int(v) for k,v in f.items()};key=r['id']
                if key in draws:raise ValueError('duplicate draw identity')
                draws[key]=r
            elif 'AFW CopyResource V81 ' in line:
                key=int(f['id'])
                if key in resources:raise ValueError('duplicate resource')
                resources[key]=f
            elif 'AFW CopyCall V81 ' in line:
                key=int(f['id'])
                if key in copies:raise ValueError('duplicate copy')
                copies[key]=f
            elif 'AFW CopyBinding V81 ' in line:compute_bindings.append(f)
            elif 'AFW RenderCatalog V79 ' in line:
                key=int(f['id'])
                if key in compute:raise ValueError('duplicate compute identity')
                compute[key]=f
            elif 'AFW DrawLedger V84 ' in line:draw_summary.append({k:int(v) for k,v in f.items()})
            elif 'AFW CopyLedger V81 ' in line:copy_summary.append({k:int(v) for k,v in f.items()})
        if len(summary)!=1 or summary[0].get('complete')!=1 or summary[0].get('failures')!=0:
            raise ValueError('missing or failed post completion')
        if summary[0]['frames']!=72 or summary[0]['results']!=72 or len(frames)!=72 or len(exclusions)!=72:
            raise ValueError('post sample count')
        if summary[0]['worldIncluded'] or summary[0]['policyChanges'] or summary[0]['ordinaryFramesInstrumented']:
            raise ValueError('changed diagnostic boundary/policy')
        if set(frames)!=set(events) or set(frames)!=set(exclusions):raise ValueError('frame/event/exclusion identity mismatch')
        counted=Counter();identities=set();keys=Counter();phase_eyes=defaultdict(Counter)
        for seq,r in frames.items():
            p,o,m,e=r['phase'],r['ordinal'],r['mode'],r['eye']
            if p not in range(6) or o not in WANTED or m!=(0 if p in (0,5) else 1 if p in (1,4) else 2) or e!=seq%2:
                raise ValueError('invalid frame selection')
            if (p,o) in identities:raise ValueError('duplicate phase ordinal')
            identities.add((p,o));counted[p]+=1;phase_eyes[p][e]+=1
            if exclusions[seq]!={k:r[k] for k in ('seq','eye','phase','mode','ordinal')}:raise ValueError('exclusion mismatch')
            if not r['valid'] or r['disjoint'] or r['reason'] or len(events[seq])!=r['events']:
                raise ValueError('invalid/incomplete diagnostic query')
            if not all(math.isfinite(r[k]) and r[k]>=-.000001 for k in ('totalMs','exclusiveMs','unattributedMs')) or not 0<r['totalMs']<200:
                raise ValueError('invalid post time')
            if abs(r['totalMs']-r['exclusiveMs']-r['unattributedMs'])>.000003:raise ValueError('invalid post partition')
            for i,x in enumerate(events[seq]):
                if x['event']!=i or x['stage'] not in NAMES or x['id']<0 or x['parent'] not in (4294967295,*range(i)):
                    raise ValueError('event order/parent')
                if not all(math.isfinite(x[k]) and x[k]>=-.000001 for k in ('inclusiveMs','exclusiveMs')) or x['exclusiveMs']>x['inclusiveMs']+.000001:
                    raise ValueError('invalid event time')
                children=sum(v['inclusiveMs'] for v in events[seq] if v['parent']==i)
                if abs(x['inclusiveMs']-children-x['exclusiveMs'])>(len(events[seq])+.1)*.000001:raise ValueError('nested inclusive double counting')
                keys[x['stage'],x['id']]+=1
                synthetic.append(f"AFW Work render detail seq={seq} eye={e} stage={NAMES[x['stage']]} id={x['id']} calls=1")
            if abs(sum(x['exclusiveMs'] for x in events[seq])-r['exclusiveMs'])>(r['events']+.1)*.000001:raise ValueError('event/frame cost mismatch')
        if identities!={(p,o) for p in range(6) for o in WANTED} or any(set(v)!={0,1} or min(v.values())<4 for v in phase_eyes.values()):
            raise ValueError('missing phase/source-eye samples')
        if len(draw_summary)!=1 or len(copy_summary)!=1:raise ValueError('missing draw/copy completion')
        ds,cs=draw_summary[0],copy_summary[0]
        if ds['failures'] or cs['failures'] or ds['complete']!=1 or cs['complete']!=1:raise ValueError('failed/overflowed catalog')
        if (ds['objects'],ds['draws'])!=(len(objects),len(draws)) or ds['events']!=sum(v for (stage,_),v in keys.items() if stage==31):
            raise ValueError('draw counts')
        if (cs['resources'],cs['copies'],cs['bindings'])!=(len(resources),len(copies),len(compute_bindings)):
            raise ValueError('resource counts')
        for idx,r in draws.items():
            if keys[31,idx]!=r['observed']:raise ValueError('draw issue conservation')
        for idx,r in copies.items():
            if keys[29,idx]!=int(r['observed']) or int(r['src']) not in resources or int(r['dst']) not in resources:raise ValueError('copy issue/resource conservation')
        if cs['computeEvents']!=sum(v for (stage,_),v in keys.items() if stage==27) or cs['copyEvents']!=sum(int(x['observed']) for x in copies.values()):
            raise ValueError('compute/copy event counts')
        for b in compute_bindings:
            if int(b['resource']) not in resources or int(b['shader']) and int(b['shader']) not in compute:raise ValueError('unresolved compute binding')
        for (stage,idx) in keys:
            if stage==27 and idx and idx not in compute:raise ValueError('unresolved compute shader')
            if stage==31 and idx not in draws:raise ValueError('unresolved draw')
            if stage==29 and idx not in (3,4,5,6) and idx not in copies:raise ValueError('unresolved transfer')
        for line in backend.splitlines():
            if 'AFW RenderTiming V122 sample ' not in line:continue
            f=fields(line);seq=int(f['seq'])
            if (f.get('postAudit')=='1')!=(seq in exclusions):raise ValueError('diagnostic timing not excluded')
    except (KeyError,ValueError,TypeError,OverflowError) as ex:reasons.append('Invalid post audit: '+str(ex))
    states=parse_states(inp,'\n'.join(synthetic),draws,resources,copies,objects)
    reasons.extend(states['invalidReasons'])
    ranked={};frame_times={}
    for mode in range(3):
        selected=[r for r in frames.values() if r['mode']==mode and r['valid']]
        frame_times[MODES[mode]]={k:stats([r[k] for r in selected]) for k in ('totalMs','exclusiveMs','unattributedMs')}
        groups=defaultdict(list)
        for r in selected:
            by_key=defaultdict(lambda:dict(exclusive=0,inclusive=0,calls=0))
            for x in events[r['seq']]:
                row=by_key[x['stage'],x['id']];row['exclusive']+=x['exclusiveMs'];row['inclusive']+=x['inclusiveMs'];row['calls']+=1
            for key,row in by_key.items():groups[key].append(row)
        rows=[]
        for (stage,idx),values in groups.items():
            identity=draws.get(idx,{}) if stage==31 else compute.get(idx,{}) if stage==27 else copies.get(idx,{}) if stage==29 else dict(method=states['methods'].get(idx,'unknown'))
            variants=[dict(id=n,method=s['methodName'],viewports=s['decodedViewports'],bindings=s['bindings']) for n,s in states['states'].items() if stage==31 and s['draw']==idx and 'methodName' in s]
            graphics={k:states['identities'].get(identity.get(k),{}) for k in ('vs','ps','gs')} if stage==31 else {}
            rows.append(dict(stage=NAMES[stage],id=idx,identity=identity,graphics=graphics,states=variants,
                exclusiveMs=stats([v['exclusive'] for v in values]),inclusiveMs=stats([v['inclusive'] for v in values]),calls=stats([v['calls'] for v in values])))
        ranked[MODES[mode]]=sorted(rows,key=lambda x:-(x['exclusiveMs']['median'] or 0))
    reasons=sorted(set(reasons))
    if reasons:base['comparison']=None
    return dict(version='V123',complete=not reasons,reasons=reasons,renderOnly=base,
        postFrames=frame_times,ranked=ranked,inventory=states,computeShaders=compute,computeBindings=compute_bindings,
        resources=resources,copies=copies,diagnosticFrames=len(frames),policyChanges=False,
        boundary='world_return_to_first_submit_or_player_return',includesGPUQueueIdle=True,appGPUBusyTime=False,
        savingsCapEstablished=False,wholeSingleEyePipeline=False,limits=__doc__)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('backend',type=Path);p.add_argument('input',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();r=report(a.backend.read_text(encoding='utf-8-sig'),a.input.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n',encoding='utf-8');print(json.dumps(dict(complete=r['complete'],reasons=r['reasons'],comparison=r['renderOnly']['comparison'],postFrames=r['postFrames']),indent=2))
    raise SystemExit(0 if r['complete'] else 1)
