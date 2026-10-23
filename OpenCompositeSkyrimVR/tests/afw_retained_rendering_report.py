"""V79 batched retained work: exclusive cost per requested shader/method/operation.

Diagnostic samples are never mixed into native/AFW performance averages. The
compute ID names the shader before policy substitution, not its replacement.
"""
import argparse
from collections import defaultdict
import json
import math
import re
from pathlib import Path
from afw_render_pass_report import report as render_report
from afw_runtime_profile_report import fields, stats

DETAILED=('game_deferred','game_burley','game_shadow_raymarch','game_other_compute',
          'game_final','game_transfers','game_native_capture')
FINAL=('ISFullScreenVR','ISCopyDynamicFetchDisabled','ISCopy','ISBasicCopy',
       'ISCopySubRegionCS','ISHDRTonemapBlendCinematic','ISHDRTonemapBlendCinematicFade',
       'ISUpsampleDynamicResolution','ISCopyScaleBias','ISCopyGrayScale','ISSAOCompositeFog')
LABELS={
 'game_final':dict(enumerate(FINAL+tuple(x+'/Dispatch' for x in FINAL),1)),
 'game_transfers':dict(enumerate(('CopyResource','CopySubresourceRegion','ClearUAVUint','ClearUAVFloat','ClearRTV','ClearDSV'),1)),
 'game_native_capture':dict(enumerate(('player_material','coverage_replay_and_prepare','coverage_resolve','material_depth_snapshot'),1))}

def report(input_log,backend_log,minimum=64):
    coarse=render_report(input_log,backend_log,minimum)
    errors=[];frames={};stages=defaultdict(dict);details=defaultdict(dict);catalog={}
    detailed=DETAILED+(('game_draws',) if 'stage=game_draws ' in backend_log else ())
    if not coarse['validAttribution']:errors.append('Invalid enclosing render attribution')
    try:
        for line in input_log.splitlines():
            if 'AFW RenderCatalog V79 ' not in line:continue
            # Catalog group dimensions and binding signatures contain commas;
            # the generic scalar-log reader intentionally stops at commas.
            f=dict(re.findall(r'(\w+)=([^\s]+)',line));idx=int(f['id'])
            if idx<=0 or idx in catalog:errors.append('Duplicate or invalid shader catalog ID')
            catalog[idx]=f
        for line in backend_log.splitlines():
            if not any(s in line for s in ('AFW Work frame ','AFW Work render stage ','AFW Work render detail ')):continue
            f=fields(line);key=tuple(int(f[x]) for x in ('phase','seq','eye'))
            if 'AFW Work frame ' in line:
                if f.get('build')!='V79':errors.append('Wrong retained-work build')
                if f['valid']=='1':frames[key]=f
            elif 'AFW Work render stage ' in line:stages[key][f['stage']]=f
            else:
                item=(f['stage'],int(f['id']))
                if item in details[key]:errors.append('Duplicate detail identity')
                if item[0] not in detailed or item[1]<0:errors.append('Unknown detailed stage or invalid ID')
                row={v:float(f[v]) for v in ('exclusiveMs','cpuExclusiveMs')};row['calls']=int(f['calls'])
                if not all(math.isfinite(v) and v>=0 for v in row.values()) or row['calls']==0:errors.append('Invalid detail value')
                details[key][item]=row
        if set(details)-set(frames):errors.append('Orphan detail identity')
        for key in frames:
            for stage in detailed:
                expected=stages[key][stage];dd=[v for (s,_),v in details[key].items() if s==stage]
                for field in ('exclusiveMs','cpuExclusiveMs','calls'):
                    tolerance=0 if field=='calls' else .0005
                    if abs(sum(x[field] for x in dd)-float(expected[field]))>tolerance:errors.append('Detail conservation failed: '+stage+'/'+field)
    except (KeyError,ValueError,TypeError,OverflowError) as ex:errors.append('Malformed retained-work detail: '+str(ex))
    ids=sorted({item for dd in details.values() for item in dd})
    modes={}
    for mode,phases in coarse['phaseGroups'].items():
        keys=[k for k in frames if k[0] in phases];rows=[]
        for stage,idx in ids:
            shader=catalog.get(idx,{}) if stage not in LABELS and stage!='game_draws' else {}
            label=LABELS.get(stage,{}).get(idx) or shader.get('name') or 'unknown'
            values=[details[k].get((stage,idx),dict(exclusiveMs=0,cpuExclusiveMs=0,calls=0)) for k in keys]
            rows.append(dict(stage=stage,id=idx,label=label,shader=shader,identityKnown=label!='unknown',
                observedSamples=sum(v['calls']>0 for v in values),**{field:stats([v[field] for v in values]) for field in ('exclusiveMs','cpuExclusiveMs','calls')}))
        modes[mode]=sorted(rows,key=lambda r:r['exclusiveMs'].get('mean',0),reverse=True)
    return dict(schema=1,validAttribution=not errors,invalidReasons=sorted(set(errors)),modes=modes,
        coarse=coarse,shaderCatalog=catalog,limits=__doc__+' Costs include scheduling gaps and instrumentation. Only observed boundaries are identified; other work remains in enclosing residuals. Zero unobserved cost is not evidence an effect is free. No quality-reducing skip is tested.')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True)
    a=p.parse_args();r=report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(dict(validAttribution=r['validAttribution'],invalidReasons=r['invalidReasons'])))
    raise SystemExit(0 if r['validAttribution'] else 1)
