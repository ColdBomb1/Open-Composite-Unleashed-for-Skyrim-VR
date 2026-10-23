"""V90 single-session native / dense / queued / queued / dense / native comparison."""
import argparse
import json
from pathlib import Path
import re
from afw_performance_compare_report import report, fields

def repair_report(input_log, backend_log, minimum=64, *, world=False):
    lines=backend_log.splitlines();reasons=[]
    phases=[fields(line) for line in lines if 'AFW Compare phase=' in line]
    expected=['native','copied','shared','shared','copied','native','shared'] if world else ['native','dense','queued','queued','dense','native','queued']
    if len(phases)!=7 or any(f.get('phase')!=str(n) or f.get('layout')!=('V92-NCSSCN' if world else 'V90-NDQQDN') or
            f.get('world' if world else 'repair')!=expected[n] or f.get('aborted')!='0' or f.get('complete')!=str(int(n==6)) or
            (world and f.get('repair')!=('native' if n in (0,5) else 'queued')) for n,f in enumerate(phases)):
        reasons.append('Missing or incorrect six-phase schedule')
    receipts=[fields(line) for line in lines if 'AFW Compare capture ' in line]
    count=sum('AFW Compare frame ' in line or 'AFW Work frame ' in line for line in lines)
    if len(receipts)!=1 or receipts[0].get('records')!=str(count) or receipts[0].get('dropped')!='0':
        reasons.append('Original deferred capture is incomplete')
    # Route changes must actually execute. A schedule request alone is not evidence.
    active={}
    for line in lines:
        if 'AFW RepairQueue V90 ' in line:
            f=fields(line);phase=f.get('phase')
            if phase in ('1','2','3','4'):active.setdefault(phase,set()).add(f.get('active'))
    required={str(n):{'1' if world or n in (2,3) else '0'} for n in (1,2,3,4)}
    # V92 compares snapshot ownership with the same queued-repair policy.
    # Its normal safety fallback can run while native hands/history recover.
    # Require actual queued execution in every phase, retain every timing row,
    # and expose mixed receipts rather than claiming exclusively queued samples.
    # V90's dense-versus-queued experiment still requires pure route receipts.
    route_warnings=[]
    if world:
        if set(active)!=set(required) or any('1' not in values or not values<={'0','1'} for values in active.values()):
            reasons.append('Correct dense/queued execution receipts required for every AFW phase')
        for phase,values in sorted(active.items()):
            if values=={'0','1'}:
                route_warnings.append('Queued-repair safety fallback observed in phase '+phase+
                    '; receipts lack measurement age, so exclusively queued timing samples are unverified')
    elif active!=required:reasons.append('Correct dense/queued execution receipts required for every AFW phase')
    if world:
        for marker,field in [('AFW WorldCache V92 ','shared'),('AFW WorldUI V92 ','fused')]:
            routes={}
            for line in lines:
                if marker in line:
                    f=fields(line);phase=f.get('phase')
                    if phase in ('1','2','3','4'):routes.setdefault(phase,set()).add(f.get(field))
            if routes!={'1':{'0'},'2':{'1'},'3':{'1'},'4':{'0'}}:
                reasons.append('Correct '+field+' execution receipts required for every AFW phase')
    def subset(selected):
        # Project each symmetric pair onto the existing thoroughly validated
        # ABBA reporter. Recount the subset, retaining the raw six-phase log.
        mapping={0:0,selected[0]:1,selected[1]:2,5:3};output=[];records=0
        for line in lines:
            if 'AFW Compare phase=' in line or 'AFW Compare capture ' in line:continue
            if 'AFW Compare ' in line or 'AFW Work ' in line:
                f=fields(line)
                if 'phase' in f:
                    phase=int(f['phase'])
                    if phase not in mapping:continue
                    line=re.sub(r'\bphase=\d+',f'phase={mapping[phase]}',line)
                if 'AFW Compare frame ' in line or 'AFW Work frame ' in line:records+=1
            output.append(line)
        output+=['AFW Compare phase=4 mode=afw complete=1 aborted=0 build=V79',
                 f'AFW Compare capture records={records} dropped=0 deferred=1 build=V79']
        return report(input_log,'\n'.join(output),minimum)
    dense=subset((1,4));queued=subset((2,3))
    if not dense['validComparison']:reasons+=['Dense: '+v for v in dense['invalidReasons']]
    if not queued['validComparison']:reasons+=['Queued: '+v for v in queued['invalidReasons']]
    result=dict(schema=1,build=dense['build'] if dense['build']==queued['build'] else None,validComparison=not reasons,invalidReasons=reasons,dense=dense,queued=queued,
        limits='Single session NDQQDN. Native endpoints shared by both comparisons. GPU elapsed intervals may include CPU starvation. Do not sum overlapping parent stages or claim headset FPS from these intervals.')
    if not reasons:
        a,b=dense['means']['afw'],queued['means']['afw']
        result.update(incrementalSavedMs=a['totalMs']-b['totalMs'],repairPreparationSavedMs=a['compositorMs']-b['compositorMs'],
            stablePhaseMeans=dense['stablePhaseMeans'] and queued['stablePhaseMeans'])
    if world:
        result['copied']=result.pop('dense');result['shared']=result.pop('queued')
        result['repairExecution']={phase:sorted(values) for phase,values in sorted(active.items())}
        result['executionWarnings']=route_warnings
        result['exclusivelyQueuedReceipts']=active==required
        if 'repairPreparationSavedMs' in result:result['preparationSavedMs']=result.pop('repairPreparationSavedMs')
        result['limits']='Single session NCSSCN. Both AFW routes request V90 queued repair with its normal safety fallback; inspect executionWarnings before claiming exclusively queued execution. Native endpoints shared. Savings must include render-time snapshot copies and submission-time work. Do not sum overlapping stages or claim headset FPS from GPU elapsed intervals.'
    return result

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
    r=repair_report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(r,indent=2));raise SystemExit(0 if r['validComparison'] else 1)
