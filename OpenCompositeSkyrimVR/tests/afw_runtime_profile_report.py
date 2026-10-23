"""Actual-AFW stage costs. No gross or net saving is inferred without a paired native control."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re
import statistics

STAGES=('render','compositor','cache','current_eye','temporal_eye','history_kernel',
        'stereo_depth','stereo_color','body_depth','body_resolve','native_hands','ui','output','pacing','current_copy','camera_motion','cache_textures','depth_extract')
def fields(line):
    return dict(re.findall(r'(\w+)=([^\s,]+)',line))
def yes(value):
    return str(value).lower() in ('1','true')
def stats(values):
    return dict(samples=len(values),mean=statistics.mean(values),median=statistics.median(values),
                p95=sorted(values)[min(len(values)-1,int(len(values)*.95))])
def report(input_log,backend_log,minimum=96):
    reasons=[];frames={};stages=defaultdict(dict);rejected=Counter();receipts=[]
    ready=False;complete=False;build=None;frame_builds=set()
    for line in input_log.splitlines():
        if 'AFW RuntimeEye V1' in line:
            f=fields(line);ready=yes(f.get('ready')) and f.get('isolation')=='0' and f.get('warp')=='1' and f.get('preparation')=='1'
            build=f.get('build')
        if 'AFW RuntimeEye sample ' in line:receipts.append(fields(line))
        if 'AFW SceneEye observer failure' in line or 'AFW EngineEye unexpected' in line:
            reasons.append('Runtime render policy reported a failure')
    for line in backend_log.splitlines():
        if 'AFW RuntimeGPU frame ' in line:
            f=fields(line);key=(int(f['seq']),int(f['eye']))
            frame_builds.add(f.get('build'))
            if not yes(f['valid']):rejected[f.get('reason','unknown')]+=1;continue
            if key in frames:reasons.append('Duplicate frame identity')
            frames[key]=f;complete|=yes(f.get('complete'))
        elif 'AFW RuntimeGPU stage ' in line:
            f=fields(line);key=(int(f['seq']),int(f['eye']));stage=f['stage']
            if stage in stages[key]:reasons.append('Duplicate stage')
            stages[key][stage]=f
    if not ready:reasons.append('Actual AFW runtime policy not ready')
    if not build or (frame_builds and frame_builds!={build}):reasons.append('Missing/mismatched runtime build identity')
    if not complete:reasons.append('Bounded stage profile did not complete')
    by_eye=Counter(k[1] for k in frames)
    if any(by_eye[e]<minimum for e in (0,1)):reasons.append('Insufficient valid samples for both eyes')
    expected_stages=STAGES if any('depth_extract' in ss for ss in stages.values()) else STAGES[:17] if any('camera_motion' in ss for ss in stages.values()) else (STAGES[:15] if any('current_copy' in ss for ss in stages.values()) else (STAGES[:14] if any('pacing' in ss for ss in stages.values()) else STAGES[:13]))
    for key,f in frames.items():
        ss=stages[key]
        if set(ss)!=set(expected_stages):reasons.append('Missing/unknown stage');continue
        player,render,total=map(float,(f['playerMs'],f['renderMs'],f['totalMs']))
        if not 0<=player<=render<=total<200:reasons.append('Invalid endpoints')
        exclusive=sum(float(s['exclusiveMs']) for s in ss.values())
        if abs(exclusive-total)>.0001:reasons.append('Exclusive stage costs do not sum to total')
        for stage,s in ss.items():
            if float(s['exclusiveMs'])<0 or float(s['inclusiveMs'])+.00001<float(s['exclusiveMs']):
                reasons.append('Invalid stage cost')
        for stage,calls in (('cache',2),('current_eye',1),('temporal_eye',1),('history_kernel',2-int(ss.get('current_copy',{}).get('calls',0))),('output',1)):
            if int(ss[stage]['calls'])!=calls:reasons.append('Incomplete actual AFW pipeline')
    if any(key not in frames for key in stages):reasons.append('Orphan stage identity')
    if {int(r['eye']) for r in receipts}!={0,1}:reasons.append('Missing eye policy receipts')
    for r in receipts:
        if not yes(r['restored']) or not yes(r['policy']) or int(r['stateFailures']):
            reasons.append('Render policy state/restore failure')
        if int(r['sceneMono'])<=0 or int(r['sceneConfirmed'])<=0:
            reasons.append('Scene reductions unconfirmed')
    result=dict(schema=1,version=build,validProfile=not reasons,invalidReasons=sorted(set(reasons)),
                validFrames=len(frames),samplesByEye=dict(by_eye),rejectedFrames=dict(rejected),
                runtimeReceipts=len(receipts),completed=complete,
                limits='Actual AFW stage profile; no native control, so no net saving percentage. GPU elapsed intervals may include queue starvation. Inclusive parent costs overlap children; use exclusive costs for totals.')
    if frames and not reasons:
        result['timings']={k:stats([float(f[k]) for f in frames.values()]) for k in ('playerMs','renderMs','totalMs')}
        result['stages']={stage:{kind:stats([float(stages[key][stage][kind]) for key in frames])
                         for kind in ('exclusiveMs','inclusiveMs')} for stage in expected_stages}
    return result
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig',errors='replace'),a.backend.read_text(encoding='utf-8-sig',errors='replace'))
    a.output.write_text(json.dumps(r,indent=2)+'\n',encoding='utf-8');print(json.dumps(r,indent=2));raise SystemExit(0 if r['validProfile'] else 1)
