"""Paired native stereo / complete AFW ABBA results; refuse incomplete comparisons."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import statistics
from afw_runtime_profile_report import fields, yes, stats, STAGES

def report(input_log, backend_log, minimum=64):
    reasons=[]; frames={}; stages=defaultdict(dict); rejected=Counter(); complete=False
    capture_receipts=[]; frame_lines=0; work_lines=0
    runtime_ready=False; receipts=[]; builds=set(); mask_producer=[]; mask_consumer=[]
    native_world_eyes=set()
    render_pass_ready=False
    for line in input_log.splitlines():
        if 'AFW RenderPass V76 ' in line or 'AFW RenderPass V79 ' in line:
            f=fields(line);render_pass_ready=yes(f.get('ready')) and f.get('diagnosticOnly')=='1' and f.get('coreMarkersUnchanged')=='1' and f.get('policyChanges')=='0'
        if 'AFW RuntimeEye V1' in line:
            f=fields(line)
            runtime_ready=yes(f.get('ready')) and f.get('isolation')=='0' and f.get('warp')=='1' and f.get('preparation')=='1'
        if 'AFW RuntimeEye sample ' in line: receipts.append(fields(line))
        if 'AFW PlayerMask V72 ' in line: mask_producer.append(fields(line))
        if 'AFW SceneEye observer failure' in line or 'AFW EngineEye unexpected' in line:
            reasons.append('Render policy failure')
    for line in backend_log.splitlines():
        if 'AFW native world V75 ' in line:
            f=fields(line)
            if f.get('specialized')=='1':native_world_eyes.add(int(f['eye']))
        if 'AFW PlayerMask V72 ' in line: mask_consumer.append(fields(line))
        if 'AFW Compare capture ' in line: capture_receipts.append(fields(line))
        if 'AFW Work frame ' in line: work_lines+=1
        if 'AFW Compare phase=' in line:
            f=fields(line)
            if yes(f.get('aborted')): reasons.append('Comparison aborted')
            complete |= f.get('phase')=='4' and yes(f.get('complete')) and not yes(f.get('aborted'))
        elif 'AFW Compare frame ' in line:
            frame_lines+=1
            f=fields(line)
            builds.add(f.get('build'))
            if f.get('build') not in ('V69','V70','V71','V72','V73','V74','V75','V76','V79'): reasons.append('Wrong measurement build')
            if not yes(f['valid']): rejected[f.get('reason','unknown')]+=1; continue
            key=(int(f['phase']),int(f['seq']),int(f['eye']))
            if key in frames: reasons.append('Duplicate frame identity')
            frames[key]=f
        elif 'AFW Compare stage ' in line:
            f=fields(line); key=(int(f['phase']),int(f['seq']),int(f['eye']))
            if f['stage'] in stages[key]: reasons.append('Duplicate stage')
            stages[key][f['stage']]=f
    if len(builds)!=1: reasons.append('Mixed measurement builds')
    build=next(iter(builds)) if len(builds)==1 else None
    if build in ('V76','V79') and not render_pass_ready:reasons.append('Render pass diagnostics not ready')
    if build in ('V75','V76','V79') and native_world_eyes!={0,1}:reasons.append('Missing both-eye specialized shader receipts')
    if build in ('V74','V75','V76','V79'):
        if len(capture_receipts)!=1 or any(f.get('build')!=build or f.get('deferred')!='1' or
                f.get('dropped')!='0' or int(f.get('records',-1))!=frame_lines+work_lines for f in capture_receipts):
            reasons.append('Missing or incomplete deferred capture')
    if build in ('V72','V73','V74','V75','V76','V79'):
        if not any(f.get('scopeOnly')=='1' and f.get('legacyPlanes')=='0' and f.get('capture')=='0' for f in mask_producer):
            reasons.append('Missing scope-only producer receipt')
        if {int(f['eye']) for f in mask_consumer if f.get('scopeOnly')=='1' and f.get('nativeReady')=='1' and
                f.get('legacyResolveAllowed')=='0'}!={0,1}:
            reasons.append('Missing both-eye native mask receipts')
    expected_stages=STAGES if build in ('V71','V72','V73','V74','V75','V76','V79') else STAGES[:17] if build=='V70' else STAGES[:14]
    if not runtime_ready: reasons.append('AFW policy not ready')
    if not complete: reasons.append('ABBA comparison incomplete')
    if {int(f['eye']) for f in receipts}!={0,1}: reasons.append('Missing AFW eye receipts')
    for f in receipts:
        if not yes(f.get('restored')) or not yes(f.get('policy')) or int(f.get('stateFailures',1)):
            reasons.append('AFW policy restore failure')
        if int(f.get('sceneMono',0))<=0 or int(f.get('sceneConfirmed',0))<=0:
            reasons.append('AFW rendering reductions unconfirmed')
    rows=defaultdict(list)
    for key,f in frames.items():
        phase,sequence,eye=key; ss=stages[key]
        if phase not in range(4) or eye not in (0,1): reasons.append('Invalid frame identity'); continue
        native=phase in (0,3)
        if f['mode']!=('native' if native else 'afw'): reasons.append('Wrong ABBA mode')
        if set(ss)!=set(expected_stages): reasons.append('Missing or unknown stage'); continue
        render,total,pacing=map(float,(f['renderMs'],f['totalMs'],f['pacingMs']))
        values=[float(s[k]) for s in ss.values() for k in ('exclusiveMs','inclusiveMs')]
        if not all(math.isfinite(v) and v>=0 for v in [render,total,pacing]+values):
            reasons.append('Nonfinite or negative timings'); continue
        if not 0<=pacing<render<=total<200: reasons.append('Invalid endpoints')
        if abs(sum(float(s['exclusiveMs']) for s in ss.values())-total)>.0001: reasons.append('Stage sum mismatch')
        if abs(float(ss['pacing']['inclusiveMs'])-pacing)>.0001: reasons.append('Pacing mismatch')
        if abs(float(ss['render']['exclusiveMs'])+pacing-render)>.0001: reasons.append('Render boundary mismatch')
        if any(float(s['inclusiveMs'])+.00001<float(s['exclusiveMs']) for s in ss.values()): reasons.append('Invalid stage inclusion')
        if native:
            if any(int(ss[s]['calls']) or float(ss[s]['exclusiveMs']) for s in expected_stages if s not in ('render','compositor','pacing')):
                reasons.append('Native control contains AFW work')
        else:
            expected=dict(cache=2,current_eye=1,temporal_eye=1,history_kernel=2,output=1)
            if build in ('V70','V71','V72','V73','V74','V75','V76','V79'): expected.update(current_copy=1,history_kernel=1,camera_motion=1,cache_textures=2)
            if build in ('V71','V72','V73','V74','V75','V76','V79'): expected['depth_extract']=2
            for s,calls in expected.items():
                if int(ss[s]['calls'])!=calls: reasons.append('Incomplete AFW pipeline')
        rows[phase].append(dict(eye=eye,renderMs=render-pacing,totalMs=total-pacing,
                               compositorMs=total-render,pacingMs=pacing,stages=ss))
    if any(key not in frames for key in stages): reasons.append('Orphan stages')
    for phase in range(4):
        counts=Counter(r['eye'] for r in rows[phase])
        if phase in (0,3):
            if sum(counts.values())<2*minimum: reasons.append('Insufficient native samples')
        elif any(counts[e]<minimum for e in (0,1)): reasons.append('Insufficient AFW eye samples')
    phases={str(p):{m:stats([r[m] for r in rr]) for m in ('renderMs','compositorMs','totalMs','pacingMs')}
            for p,rr in rows.items() if rr}
    drift=None
    if '0' in phases and '3' in phases:
        a,b=(phases[p]['totalMs']['mean'] for p in ('0','3'))
        drift=abs(a-b)/max((a+b)/2,1e-9)*100
        if drift>10: reasons.append('Native controls drift by more than 10 percent')
    afw_drift=None; stability_warnings=[]
    if '1' in phases and '2' in phases:
        a,b=(phases[p]['totalMs']['mean'] for p in ('1','2'))
        afw_drift=abs(a-b)/max((a+b)/2,1e-9)*100
        if afw_drift>10:
            stability_warnings.append('AFW phase means differ by more than 10 percent; do not treat the mean as a stable optimization result')
    # Preserve the original measurement validity and every accepted sample.
    # A valid arithmetic comparison can still be unsuitable for choosing a
    # faster implementation. This symmetric check uses the existing 10% native
    # threshold; it is not a claim of within-phase stationarity or causality.
    result=dict(schema=1,build=build,validComparison=not reasons,invalidReasons=sorted(set(reasons)),
        completed=complete,validFrames=len(frames),rejectedFrames=dict(rejected),phases=phases,nativeDriftPercent=drift,
        afwDriftPercent=afw_drift,stablePhaseMeans=not reasons and afw_drift is not None and afw_drift<=10,
        stabilityWarnings=stability_warnings,
        limits='Same-run ABBA, not a simultaneous native oracle. GPU elapsed intervals can include CPU queue starvation. XR pacing is measured separately and excluded from render/total work. Inclusive parent stages overlap children. No headset-compositor timing included.')
    if not reasons:
        means={mode:{metric:statistics.mean(phases[str(p)][metric]['mean'] for p in pp)
                     for metric in ('renderMs','compositorMs','totalMs')} for mode,pp in dict(native=(0,3),afw=(1,2)).items()}
        native,afw=means['native'],means['afw']
        result.update(means=means,netSavedMs=native['totalMs']-afw['totalMs'],
            netSavingPercent=100*(native['totalMs']-afw['totalMs'])/native['totalMs'],
            renderingSavedMs=native['renderMs']-afw['renderMs'],
            additionalCompositorMs=afw['compositorMs']-native['compositorMs'])
        afw_rows=rows[1]+rows[2]
        result['afwStages']={s:{k:stats([float(r['stages'][s][k]) for r in afw_rows])
                               for k in ('exclusiveMs','inclusiveMs')} for s in expected_stages}
    return result

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(r,indent=2))
    raise SystemExit(0 if r['validComparison'] else 1)
