"""Summarize all six V90 phases without mixing work samples into timings."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import statistics
from afw_runtime_profile_report import fields, stats

def analyze(folder):
    comparison=json.loads((folder/'comparison.json').read_text())
    diagnostics=json.loads((folder/'submission-diagnostics.json').read_text())
    draws=json.loads((folder/'draw-costs.json').read_text())
    assert comparison['validComparison'] and diagnostics['validDiagnostics'] and draws['validAttribution']
    frames={};stages=defaultdict(dict);work=[]
    for line in (folder/'OCUnleashedSKSE.log').read_text(encoding='utf-8-sig').splitlines():
        if not any(s in line for s in ('AFW Compare frame ','AFW Compare stage ','AFW Work frame ')):continue
        f=fields(line);key=tuple(int(f[k]) for k in ('phase','seq','eye'))
        if 'AFW Compare stage ' in line:stages[key][f['stage']]=float(f['inclusiveMs'])
        elif 'AFW Work frame ' in line:work.append(f)
        elif f['valid']=='1':
            assert key not in frames;frames[key]=f
    assert set(frames)==set(stages)
    phases={};names=('native','dense','queued','queued','dense','native')
    chain=('history_kernel','stereo_depth','stereo_color','native_hands')
    for phase in range(6):
        keys=[k for k in frames if k[0]==phase]
        def summarize(keys):
            return dict(samples=len(keys),stages={stage:stats([stages[k][stage] for k in keys]) for stage in chain},
                        repairChain=stats([sum(stages[k][s] for s in chain) for k in keys]))
        phases[str(phase)]=dict(mode=names[phase],**summarize(keys),
            byEye={str(e):summarize([k for k in keys if k[2]==e]) for e in (0,1) if any(k[2]==e for k in keys)})
    # Equal-weight phase means, consistent with the comparison; keep every sample.
    modes={}
    for mode,pp in dict(native=(0,5),dense=(1,4),queued=(2,3)).items():
        phase_data=[diagnostics['phases'][str(p)] for p in pp]
        modes[mode]={metric:statistics.mean(v['metrics'][metric]['mean'] for v in phase_data)
                     for metric in ('gpuRenderMs','gpuPrepMs','gpuTotalMs','cpuRenderMs','cpuPrepMs')}
        modes[mode]['stages']={stage:statistics.mean(phases[str(p)]['stages'][stage]['mean'] for p in pp) for stage in chain}
        modes[mode]['repairChain']=sum(modes[mode]['stages'].values())
    feedback_path=folder/'evaluation.json'
    feedback=json.loads(feedback_path.read_text())['qualityFeedback'] if feedback_path.exists() else None
    result=dict(schema=1,validTimingSamples=len(frames),diagnosticSamples=len(work),phases=phases,modes=modes,
        comparisonStable=comparison['stablePhaseMeans'],qualityFeedback=feedback,
        limits='Scene/session averages, not a simultaneous native oracle. Original phase numbers preserved. Chain stages are disjoint siblings, not inclusive parents. Diagnostic observations remain separate. Dense rendering phase drift prevents attributing the total-mode difference to the queue.')
    (folder/'analysis.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(dict(validTimingSamples=len(frames),diagnosticSamples=len(work),modes=modes,comparisonStable=result['comparisonStable']),indent=2))
    return result

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('folder',type=Path);analyze(p.parse_args().folder)
