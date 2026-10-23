"""Validate full native-grid render-only comparisons; never call them warp timings."""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
from afw_finished_compare_report import METRICS, fields, stats

MODES = ('ordinary_native', 'render_only_blank', 'render_only_solid',
         'render_only_solid', 'render_only_blank', 'ordinary_native')


def report(backend, inp, minimum=200):
    reasons=[]; rejected=Counter(); phases=defaultdict(list); receipts=[]
    outputs={}; selected=defaultdict(set); seen=set(); ordinals=set()
    if 'AFW FinishedScene V118 native_owner ' not in inp:
        reasons.append('Native player-view owner not witnessed')
    if 'AFW EngineEye unexpected' in inp or 'observer failure' in inp:
        reasons.append('Engine observer failed')
    for line in backend.splitlines():
        if 'AFW RenderOnly V122 STOPPED' in line:
            reasons.append('Render-only experiment stopped')
        try:
            if 'AFW RenderCompare V122 phase=' in line:
                f=fields(line); receipts.append((int(f['phase']),int(f['frames']),int(f['completed']),f['mode']))
            if 'AFW RenderOutput V122 phase=' in line:
                f=fields(line); phase,eye=int(f['phase']),int(f['eye']); key=(phase,eye)
                size=tuple(map(int,f['source'].split('x'))); out=tuple(map(int,f['realOutput'].split('x')))
                fov=tuple(map(float,f['fov'].split(',')))
                if (phase not in range(6) or eye not in (0,1) or key in outputs or len(size)!=2 or min(size)<=0 or
                    size!=out or len(fov)!=4 or not all(map(math.isfinite,fov)) or fov[0]>=fov[1] or fov[2]==fov[3] or
                    any(f.get(k)!='0' for k in ('canvas','history','reconstruction','playerSO')) or
                    f.get('partner')!=('original' if phase in (0,5) else 'black_1x1' if phase in (1,4) else 'gray_native_grid')):
                    reasons.append('Invalid native-grid/output witness')
                else: outputs[key]=(size,fov)
            if 'AFW RenderReceipt V122 seq=' in line:
                f=fields(line); seq,eye,phase=map(int,(f['seq'],f['eye'],f['phase']))
                q,m=map(int,(f['depthQualified'],f['depthMono']))
                if (phase not in (1,2,3,4) or eye not in (0,1) or eye!=seq%2 or seq<=0 or
                    f['depthClosed']!='1' or f['depthObserver']!='1' or f['restored']!='1' or q!=m or q<0 or
                    any(f[k]!='0' for k in ('depthRejected','depthFailures','playerRetainedVertices')) or
                    int(f['world'])<=0 or int(f['deferred'])<=0 or not 0<int(f['issuedGroups'])<int(f['nativeGroups'])):
                    reasons.append('Uncertified selected rendering')
                else: selected[phase].add(eye)
            if 'AFW RenderTiming V122 sample ' not in line: continue
            f=fields(line); seq,phase,ordinal=map(int,(f['seq'],f['phase'],f['ordinal']))
            if f.get('valid')!='1' or f.get('disjoint')!='0' or f.get('reason')!='0':
                rejected['invalid_query']+=1;continue
            if (phase not in range(6) or seq<=0 or ordinal<=0 or seq in seen or (phase,ordinal) in ordinals or
                f.get('mode')!=MODES[phase] or f.get('reference')!='ordinary_native' or f.get('markers')!='481'):
                reasons.append('Invalid timing identity/boundary');continue
            seen.add(seq);ordinals.add((phase,ordinal))
            values={k:float(f[k]) for k in METRICS}
            if (not all(math.isfinite(x) and x>=0 for x in values.values()) or not 0<values['totalMs']<200 or
                abs(sum(values[k] for k in METRICS[:-1])-values['totalMs'])>.000004 or values['boundaryCopiesMs']!=0):
                reasons.append('Invalid timing partition');continue
            if f.get('settle') not in ('0','1') or (ordinal<=120)!=(f['settle']=='1'):
                reasons.append('Settling receipt mismatch');continue
            if ordinal<=120: rejected['settling']+=1;continue
            if f.get('postAudit') not in (None,'0','1'):
                reasons.append('Invalid post audit exclusion');continue
            if f.get('postAudit')=='1': rejected['post_audit']+=1;continue
            phases[phase].append(values)
        except (KeyError, ValueError, OverflowError): reasons.append('Malformed benchmark receipt')
    if receipts!=[(p,p*512,int(p==6),MODES[p] if p<6 else 'ordinary_native') for p in range(7)]:
        reasons.append('Balanced complete-pair schedule incomplete or duplicated')
    if set(outputs)!={(p,e) for p in range(6) for e in (0,1)}:
        reasons.append('Native source/output witnesses missing')
    else:
        for p in range(6):
            for e in (0,1):
                if outputs[p,e]!=outputs[0,e]: reasons.append('Source/output resolution or FOV changed across modes')
        if outputs[0,0][0]!=outputs[0,1][0]: reasons.append('Physical eye grids differ')
    for p in range(6):
        if len(phases[p])<minimum: reasons.append(f'Insufficient settled samples in phase {p}')
        if p in (1,2,3,4) and selected[p]!={0,1}: reasons.append(f'Both selected physical eyes not certified in phase {p}')
    phase_metrics={str(p):{k:stats([r[k] for r in rows]) for k in METRICS} for p,rows in phases.items() if rows}
    modes={}
    for mode in dict.fromkeys(MODES):
        rows=[row for p in range(6) if MODES[p]==mode for row in phases[p]]
        if rows: modes[mode]={k:stats([r[k] for r in rows]) for k in METRICS}
    drift={}
    for a,b in ((0,5),(1,4),(2,3)):
        if str(a) in phase_metrics and str(b) in phase_metrics:
            x,y=[phase_metrics[str(p)]['totalMs']['median'] for p in (a,b)]
            drift[MODES[a]]=100*abs(x-y)/max(x,y)
    warning=any(v>10 for v in drift.values()); comparison=None
    if not reasons and not warning:
        n,b,s=[modes[m] for m in MODES[:3]]
        nt,bt,st=[v['totalMs']['median'] for v in (n,b,s)]
        ne,be,se=[v['engineMs']['median'] for v in (n,b,s)]
        comparison=dict(nativeIntervalMs=nt,renderOnlyBlankMs=bt,renderOnlySolidMs=st,
            blankSavedMs=nt-bt,blankReductionPercent=100*(nt-bt)/nt,
            solidSavedMs=nt-st,solidReductionPercent=100*(nt-st)/nt,
            solidVsBlankCostMs=st-bt,nativeEngineIntervalMs=ne,blankEngineIntervalMs=be,
            solidEngineIntervalMs=se,blankEngineSavedMs=ne-be,solidEngineSavedMs=ne-se)
    return dict(version='V122',complete=not reasons,reasons=sorted(set(reasons)),
        reference='ordinary_native_at_identical_source_grid_and_FOV',phases=phase_metrics,modes=modes,
        outputs={f'{p}/{e}':dict(size=size,fov=fov) for (p,e),(size,fov) in outputs.items()},
        comparison=comparison,driftPercent=drift,driftWarning=warning,rejected=dict(rejected),
        boundary='native_player_view_entry_to_second_XR_image_queued',includesGPUQueueIdle=True,
        includesPrePlayerWork=False,appGPUBusyTime=False,warpGeneration=False,overscan=False,
        blankPartnerSubImage='1x1 initialized black texel; real eye remains full native resolution',
        solidPartnerSubImage='full native allocation filled gray; no partner postprocessing',
        entireSingleEyePipeline=False,toneExposureBloomRetained=True,
        reconstructionMetric='Receipt-validation interval; no reconstruction GPU work is queued')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('backend_log',type=Path);p.add_argument('input_log',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();r=report(a.backend_log.read_text(encoding='utf-8-sig',errors='replace'),a.input_log.read_text(encoding='utf-8-sig',errors='replace'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(r,indent=2));return 0 if r['complete'] else 1

if __name__=='__main__':raise SystemExit(main())
