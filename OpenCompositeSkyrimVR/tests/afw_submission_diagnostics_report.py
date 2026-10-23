"""V74+ CPU submission, phase-age and separately sampled pipeline work diagnostics.

These do not replace the paired GPU performance report or select faster samples.
"""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
from afw_runtime_profile_report import fields, stats, STAGES

COUNTERS=('iaVertices','iaPrimitives','vs','gs','gsPrimitives','clipIn','clipOut','ps','hs','ds','cs')

def report(log):
    errors=[]; frames={}; cpu={}; stages=defaultdict(dict); counters=defaultdict(dict); receipts=[]
    six_phase=any(layout in log for layout in ('layout=V90-NDQQDN','layout=V92-NCSSCN'))
    phase_count=6 if six_phase else 4
    native_phases=(0,5) if six_phase else (0,3)
    continuous_phase=3 if six_phase else 2
    def key(f, family): return (family,int(f['phase']),int(f['seq']),int(f['eye']))
    def add(table,k,value):
        if k in table: errors.append('Duplicate diagnostic identity')
        table[k]=value
    try:
        for line in log.splitlines():
            if 'AFW Compare capture ' in line: receipts.append(fields(line))
            for family in ('Compare','Work'):
                prefix='AFW '+family+' '
                if prefix+'frame ' in line:
                    f=fields(line);add(frames,key(f,family),f)
                elif prefix+'cpu frame ' in line:
                    f=fields(line);add(cpu,key(f,family),f)
                elif prefix+'cpu stage ' in line:
                    f=fields(line);add(stages[key(f,family)],f['stage'],f)
                elif family=='Work' and prefix+'counters ' in line:
                    f=fields(line);add(counters[key(f,family)],f['interval'],f)
        builds={f.get('build') for f in frames.values()}
        build=next(iter(builds)) if len(builds)==1 else None
        if build not in ('V74','V75','V76','V79'):errors.append('Wrong or mixed measurement build')
        if len(receipts)!=1 or any(f.get('build')!=build or f.get('deferred')!='1' or
                int(f.get('records',-1))!=len(frames) or f.get('dropped')!='0' for f in receipts):
            errors.append('Missing or incomplete deferred capture')
        if {k[1:] for k in frames if k[0]=='Compare'} & {k[1:] for k in frames if k[0]=='Work'}:errors.append('Counter and timing samples overlap')
        valid={k:f for k,f in frames.items() if f['valid']=='1'}
        if not valid:errors.append('No valid diagnostic frames')
        if set(cpu)!=set(valid) or set(stages)!=set(valid):errors.append('CPU/GPU identities differ')
        work_expected={k for k,f in valid.items() if k[0]=='Work' and f.get('countersValid')=='1'}
        if set(counters)!=work_expected:errors.append('Counter identities differ')
        timing=defaultdict(list); work=defaultdict(list); unavailable=0
        for k,f in frames.items():
            family,phase,seq,eye=k
            if phase not in range(phase_count) or eye not in (0,1) or seq<=0:errors.append('Invalid frame identity')
            if f.get('build')!=build or f.get('mode')!=('native' if phase in native_phases else 'afw'):errors.append('Wrong build or mode')
            if family=='Work' and f.get('excludedFromTiming')!='1':errors.append('Work sample not isolated')
            if f['valid']!='1':continue
            phase_age,mode_age=int(f['phaseFrame']),int(f['modeFrame'])
            if phase_age<64 or mode_age<phase_age or (phase!=continuous_phase and phase_age!=mode_age):errors.append('Invalid phase age')
            c=cpu.get(k);ss=stages.get(k,{})
            if not c or set(ss)!=set(STAGES):errors.append('Missing CPU stages');continue
            if c.get('build')!=build or c.get('mode')!=f['mode']:errors.append('CPU mode/build mismatch')
            render,total,pacing=(float(c[x]) for x in ('renderMs','totalMs','pacingMs'))
            values=[render,total,pacing]+[float(s[x]) for s in ss.values() for x in ('exclusiveMs','inclusiveMs')]
            if not all(math.isfinite(x) and x>=0 for x in values):errors.append('Invalid CPU timing');continue
            if not pacing<=render<=total:errors.append('Invalid CPU endpoints')
            if abs(sum(float(s['exclusiveMs']) for s in ss.values())-total)>.0001:errors.append('CPU stage sum mismatch')
            # Work samples flatten detailed render children into the core render
            # row, including copies issued inside pacing. Only pacing's exclusive
            # time remains outside that flattened row. Adding inclusive pacing
            # double counts those children. Ordinary samples have no such children.
            pacing_exclusive=float(ss['pacing']['exclusiveMs'])
            if abs(float(ss['pacing']['inclusiveMs'])-pacing)>.0001 or abs(float(ss['render']['exclusiveMs'])+pacing_exclusive-render)>.0001:errors.append('CPU render/pacing mismatch')
            if any(float(s['inclusiveMs'])+.00001<float(s['exclusiveMs']) for s in ss.values()):errors.append('CPU nesting mismatch')
            if family=='Compare':
                gpu_render,gpu_total,gpu_pacing=(float(f[x]) for x in ('renderMs','totalMs','pacingMs'))
                if not all(math.isfinite(x) and x>=0 for x in (gpu_render,gpu_total,gpu_pacing)) or not gpu_pacing<gpu_render<=gpu_total:errors.append('Invalid GPU endpoints');continue
                timing[phase].append(dict(seq=seq,eye=eye,phaseFrame=phase_age,modeFrame=mode_age,
                    gpuRenderMs=gpu_render-gpu_pacing,gpuPrepMs=gpu_total-gpu_render,gpuTotalMs=gpu_total-gpu_pacing,
                    cpuRenderMs=render-pacing,cpuPrepMs=total-render,cpuTotalMs=total-pacing,
                    cpuStages={s:{m:float(ss[s][m]) for m in ('exclusiveMs','inclusiveMs')} for s in STAGES}))
            elif k in work_expected:
                ww=counters[k]
                if set(ww)!={'render','compositor'}:errors.append('Missing counter interval');continue
                counts={interval:{name:int(w[name]) for name in COUNTERS} for interval,w in ww.items()}
                if any(x<0 or x>=2**64 for w in counts.values() for x in w.values()):errors.append('Invalid work count')
                work[phase].append(dict(eye=eye,phaseFrame=phase_age,modeFrame=mode_age,counts=counts))
            else:unavailable+=1
        phases={}
        for phase,rr in timing.items():
            rr.sort(key=lambda r:r['seq'])
            if any(b['phaseFrame']<=a['phaseFrame'] or b['modeFrame']<=a['modeFrame'] for a,b in zip(rr,rr[1:])):errors.append('Nonmonotonic sample age')
            metrics=('gpuRenderMs','gpuPrepMs','gpuTotalMs','cpuRenderMs','cpuPrepMs','cpuTotalMs')
            summarize=lambda rows:{m:stats([r[m] for r in rows]) for m in metrics}
            quarters=[]
            for i in range(4):
                q=rr[len(rr)*i//4:len(rr)*(i+1)//4]
                if q:quarters.append(dict(samples=len(q),firstModeFrame=q[0]['modeFrame'],lastModeFrame=q[-1]['modeFrame'],metrics=summarize(q)))
            phases[str(phase)]=dict(samples=len(rr),metrics=summarize(rr),quarters=quarters,
                cpuStages={s:{m:stats([r['cpuStages'][s][m] for r in rr]) for m in ('exclusiveMs','inclusiveMs')} for s in STAGES},
                byEye={str(e):summarize([r for r in rr if r['eye']==e]) for e in (0,1) if any(r['eye']==e for r in rr)})
        work_phases={str(p):{str(e):dict(samples=sum(r['eye']==e for r in rr),
            intervals={interval:{name:stats([r['counts'][interval][name] for r in rr if r['eye']==e]) for name in COUNTERS} for interval in ('render','compositor')})
            for e in (0,1) if any(r['eye']==e for r in rr)} for p,rr in work.items()}
        if set(timing)!=set(range(phase_count)):errors.append('Missing timing phase')
        if set(work)!=set(range(phase_count)) or any({r['eye'] for r in work[p]}!={0,1} for p in range(phase_count) if p not in native_phases):errors.append('Insufficient work-counter coverage')
    except (KeyError,ValueError,TypeError,OverflowError) as ex:
        errors.append('Malformed diagnostics: '+str(ex));phases={};work_phases={};unavailable=0
    return dict(schema=1,validDiagnostics=not errors,invalidReasons=sorted(set(errors)),phases=phases,
        workCounters=work_phases,unavailableCounterSamples=unavailable,
        limits='CPU and GPU clocks measure overlapping intervals; do not add them or subtract them to infer idle time. CPU spans include waits. Counters are separate diagnostic frames and never enter timing averages. Quarter summaries retain every valid timing sample; no stability-based exclusion. Invocation counts are not GPU duration or byte bandwidth.')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.backend.read_text(encoding='utf-8-sig'));a.output.write_text(json.dumps(r,indent=2)+'\n')
    print(json.dumps(dict(validDiagnostics=r['validDiagnostics'],invalidReasons=r['invalidReasons'])))
    raise SystemExit(0 if r['validDiagnostics'] else 1)
