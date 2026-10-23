"""Validate V57/V58/V59 full-output blur routing and the world inventory."""
import argparse
import json
from pathlib import Path
from collections import defaultdict
from afw_engine_eye_report import fields
from afw_world_work_report import world_work_report
V1='AFW Blur V1 ready=true kernels=exact_bytecode tiled=16x16 output=both_eyes matched=disabled compile=build_time axis=vertical build=V57'
V2='AFW Blur V2 ready=true kernels=exact_bytecode tiled=16x16 output=both_eyes matched=disabled compile=build_time axis=vertical scope=player_view identity=current_frame receipts=player_return build=V58'
V3=V2.replace('V2 ready','V3 ready').replace('build=V58','constants=payload_minimum build=V59')


def blur_validation(source,backend,attempt):
    errors=[]
    padded=V3 in source;frame_scope=V2 in source or padded
    if V1 not in source and not frame_scope:
        errors.append('Missing blur policy/readiness')
    rows=defaultdict(list);frames={};groups=defaultdict(int);benchmark_groups=defaultdict(int)
    resources=defaultdict(list)
    receipt_key=lambda r:tuple(r[k] for k in ('seq','eye','phase','attempt','trace','axis'))
    def validate_row(r,enabled):
        axis=int(r['axis']);w,h=int(r['width']),int(r['height'])
        native=w*((h+231)//232) if axis else ((w+231)//232)*h
        replace=enabled and axis==1
        issued=((w+15)//16)*((h+15)//16) if replace else native
        if r['enabled']!=str(enabled).lower() or axis not in (0,1) or min(w,h)<=0 or int(r['tagged'])<2 or int(r['seen'])!=1 or int(r['qualified'])!=1 or int(r['replaced'])!=int(replace) or int(r['rejected']) or r['restored']!='true':
            errors.append('Blur not qualified exactly once or scope not restored')
        if int(r['pixels'])!=w*h or int(r['nativeGroups'])!=native or int(r['issuedGroups'])!=issued:
            errors.append('Blur output coverage/dispatch mismatch')
        if frame_scope:
            if r['bound']!='true' or r['closed']!='true' or int(r['observed'])!=1 or int(r['world'])+int(r['afterWorld'])!=1 or int(r['beforeWorld']) or int(r['identityRejected']):
                errors.append('Blur player/frame lifetime invalid')
            if min(int(r[k]) for k in ('world','afterWorld','beforeWorld','identityRejected','outsidePlayer'))<0:
                errors.append('Invalid blur boundary counters')
        if padded:
            rs=resources[receipt_key(r)]
            if len(rs)!=1:errors.append('Missing/duplicate blur resource receipt');return
            m=rs[0]
            if int(m['reason']) or int(m['cbBytes'])<16 or int(m['cbBytes'])%16 or int(m['groupsZ'])!=1 or int(m['groupsX'])!=(w if axis else (w+231)//232) or int(m['groupsY'])!=((h+231)//232 if axis else h):
                errors.append('Blur resource contract invalid')
            if any(int(m[k])!=v for k,v in (('width',w),('height',h),('mainWidth',w),('mainHeight',h))):
                errors.append('Blur resource dimensions mismatch')
    try:
        for line in source.splitlines():
            if 'AFW Blur resources ' in line:
                r=fields(line);resources[receipt_key(r)].append(r)
        primary_attempt=[fields(l)['attempt'] for l in source.splitlines() if 'AFW EngineEye phase=0 ' in l][-1]
        matched_attempt=[fields(l)['attempt'] for l in source.splitlines() if 'AFW SceneCompare phase=0 ' in l][-1]
        witnesses=defaultdict(list)
        for line in source.splitlines():
            if 'AFW SceneEye sample ' in line:
                r=fields(line);witnesses[r['seq'],r['eye'],r['phase'],r['attempt']].append(r)
        benchmark_seen=set()
        for line in backend.splitlines():
            if 'AFW Attribution frame ' in line:
                r=fields(line)
                if int(r['attempt'])==attempt:
                    seq=int(r['seq'])
                    if seq in frames:errors.append('Duplicate blur timing frame')
                    frames[seq]=r
        for line in source.splitlines():
            if 'AFW Blur sample ' in line:
                r=fields(line)
                if r['trace']=='true' and int(r['attempt'])==attempt:
                    rows[int(r['seq']),int(r['axis'])].append(r)
                phase=int(r['phase']);eye=int(r['eye']);axis=int(r['axis'])
                if r['trace']=='false' and ((phase in range(4) and r['attempt']==primary_attempt) or (20<=phase<24 and r['attempt']==matched_attempt)):
                    key=(r['seq'],axis)
                    if key in benchmark_seen:errors.append('Duplicate benchmark blur receipt')
                    benchmark_seen.add(key);benchmark_groups[phase,eye,axis]+=1
                    witness=witnesses[r['seq'],r['eye'],r['phase'],r['attempt']]
                    if len(witness)!=1 or witness[0]['candidate']!=r['candidate'] or r['candidate']!=str(phase>=20 or phase in (1,2)).lower():
                        errors.append('Benchmark blur/controller identity mismatch')
                    validate_row(r,phase in (1,2))
                # The matched V45/scene window must retain original filters.
                if 20<=int(r['phase'])<24 and (r['enabled']!='false' or int(r['replaced'])):
                    errors.append('Matched comparison changed blur policy')
        for seq,f in frames.items():
            p,e=int(f['phase']),int(f['eye']);enabled=p in (1,2)
            if p not in range(4) or e not in (0,1):errors.append('Invalid blur timing identity');continue
            groups[p,e]+=1
            for axis in (0,1):
                rs=rows[seq,axis]
                if len(rs)!=1:errors.append('Missing/duplicate blur receipt');continue
                r=rs[0]
                if any(r[k]!=f[k] for k in ('phase','eye','attempt')) or r['candidate']!=str(enabled).lower() or r['enabled']!=str(enabled).lower():
                    errors.append('Wrong blur frame policy')
                validate_row(r,enabled)
        if any(groups[p,e]<3 for p in range(4) for e in range(2)):errors.append('Insufficient balanced blur timing frames')
        if any(benchmark_groups[p,e,axis]<6 for p in (*range(4),*range(20,24)) for e in (0,1) for axis in (0,1)):
            errors.append('Insufficient primary/matched blur receipts')
    except (ValueError,KeyError,TypeError,IndexError) as exc:errors.append(f'Malformed blur receipt: {exc}')
    return dict(valid=not errors,invalidReasons=sorted(set(errors)),frames=len(frames),scope='player_view' if frame_scope else 'world',contractVersion=3 if padded else 2 if frame_scope else 1,
                output='Both eyes; no pixels or filter taps intentionally removed',
                limits='Fine compute timers identify the original bound shader before policy routing; candidate cost for those IDs includes the tiled replacement and routing. Dispatch-group counts are not pixel counts or proof of work halving.')


def report(source,backend):
    r=world_work_report(source,backend)
    blur=blur_validation(source,backend,r['attribution']['attempt'])
    r['blur']=blur;r['optimizationAdded']=True
    version='V59' if blur['contractVersion']==3 else 'V58' if blur['scope']=='player_view' else 'V57'
    r['version']=version;r['validBlurComparison']=r['validWorldWork'] and blur['valid']
    r['valid'+version]=r['validBlurComparison']
    r['invalidReasons']=sorted(set(r['invalidReasons']+blur['invalidReasons']))
    r['limits']='V55 scene/vegetation policies plus exact-output tiled volumetric blur in primary/coverage/fine candidate blocks. Matched V45/scene window keeps original blur. Primary measures gross savings with AFW generation disabled, not net working-AFW performance. Does not establish maximum savings.'
    r['benchmark']['primary']['scope']='Scene plus vegetation and tiled full-output volumetric blur'
    return r


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(dict(version=r['version'],valid=r['validBlurComparison'],invalidReasons=r['invalidReasons'])))
    raise SystemExit(0 if r['validBlurComparison'] else 1)
