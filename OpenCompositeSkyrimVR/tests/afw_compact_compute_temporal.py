"""V169: qualify both bound deferred-mask targets across consecutive world frames.

Reuses the exact V168 shader bank and retains MAIN from its observed clear.
Geometry motion remains an explicit seed. Offscreen correctness, not timing.
"""
import argparse
from datetime import datetime
import json
from pathlib import Path
import shutil
import subprocess

import afw_compact_connected_compute as previous
import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v169-compute-temporal'
PRIOR=previous.BASE
read=settled.read
TARGETS=[68,69,70,71,72,73,1]


def prepare():
    BASE.mkdir(parents=True,exist_ok=True)
    prior=read(PRIOR/'verification.json')
    for name in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json'):
        source=PRIOR/name
        assert sha(source)==next(x['sha256'] for x in prior['assets'] if Path(x['path'])==source)
        if name!='scene-job.json':shutil.copyfile(source,BASE/name)
    job=read(PRIOR/'scene-job.json')
    job['connectedColorFrameLimit']=2
    job['connectedColorTargets']=TARGETS
    job['candidateDefinition']='connected MAIN/G-buffers/SSS/copy/deferred with bound temporal mask over two world frames; native motion seed remains'
    census.write(BASE/'scene-job.json',job)
    return job


def tests():
    prepare()
    binary=INPUT/'build/vs/Release'
    native=read(ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v145-pipeline-domain/pipeline-job.json')['nativeSource']
    # Independent fixtures use separate report/asset paths. GPU tests execute
    # serially so their diagnostics do not contend for the device.
    for device in ('hardware','warp'):
        commands=[
            ['OCUAFWCompactSceneTrialTests.exe',device,BASE/f'scene-{device}.json'],
            ['OCUAFWCompactSceneTrialTests.exe',device,BASE/f'scene-r32-{device}.json','r32'],
            ['OCUAFWCompactDepthChainTests.exe',device,BASE/f'depth-chain-{device}.json'],
            ['OCUAFWCompactComputeChainTests.exe',device,BASE/f'compute-chain-{device}.json',native,PRIOR/'overlay',PRIOR.parent/'v167-connected-raster-phase/overlay'],
        ]
        for exe,*args in commands:subprocess.run([str(binary/exe),*map(str,args)],check=True)
        # The capture implementation is unchanged; retain its already-run
        # preservation/settled-trigger test with its original asset receipt.
        shutil.copyfile(PRIOR/f'passive-{device}.json',BASE/f'passive-{device}.json')


def verify():
    job=prepare();prior=read(PRIOR/'verification.json')
    deployment=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status']=='deployed':
        originals={x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p=Path(item['path']);old=originals.get(str(p))
            if old:
                assert sha(Path(old['backup']))==old['sha256']==item['sha256']
                assert sha(p)==deployment['candidateInputSHA256' if p.suffix=='.dll' else 'testIniSHA256']
            else:assert sha(p)==item['sha256']
    else:baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==census.ORIGINAL_CS
    installed=installed_sources()
    changed={'AFWCompactConnectedCompute.h','AFWCompactComputeChainTests.cpp','AFWCompactSceneTrial.h','AFWCompactSceneTrialTests.cpp','AFWCompactDepthStream.h'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','passive','depth-chain','compute-chain'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['connectedRasterPhaseTested']
            if prefix=='depth-chain':assert r['phaseConnected']['changedPixels']==0 and r['persistentPhaseConnected']['changedPixels']==0
            if prefix=='passive':assert sha(p)==sha(PRIOR/p.name) and r['pixelsUnchanged']==663 and r['menuCycleTriggerTested']
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=9
                assert [x['maskTarget'] for x in r['temporalMaskFrames']]==[4,5,5,4]
                assert all(x['exact'] and x['comparisons']==6 and x['nativeSeedImages']==1 for x in r['temporalMaskFrames'])
                assert r['activeBurley']['exercisedPixels']>5000
                assert all(e['maxError']<.005 and e['meanError']<1e-6 and e['fixedChangedPixels']<=5 and e['oldChangedPixels']>1000 for e in r['activeBurley']['eyes'])
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),Path(__file__).with_name('test_afw_compact_compute_temporal.py')}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);source_files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);source_files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json')]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=source_files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(installed),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),newFixtureRuns=8,reusedCaptureFixtures=2,wholePipelineReady=False,performanceMeasured=False))


def configure():
    color.TARGETS=TARGETS
    mixed.BASE=BASE;census.VERSION=169;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        connectedColorTargets=color.TARGETS,connectedColorFrameLimit=2,connectedCompute=list(previous.KERNELS.values()),
        connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V169 consecutive-frame compute test armed; no game launch.')


def summarize(rows):
    comparisons=[r for r in rows if r['event']=='connected_compute']
    frames=[];failures=[]
    for end in (r for r in rows if r['event']=='depth_stream_end' and r['report'].get('computeEvents')):
        frame=end['frame'];records=[r for r in comparisons if r['frame']==frame]
        complete=True
        for kernel,count in (('burley_sss',2),('deferred_composite',6)):
            found=[r for r in records if r['kernel']==kernel]
            complete &= len(found)==1 and found[0].get('success',False) and len(found[0].get('results',[]))==count
            if len(found)==1:
                complete &= {(r['output'],r['eye']) for r in found[0].get('results',[])}=={(i,e) for i in range(count//2) for e in range(2)}
                complete &= all(r.get('available') and r.get('comparison',{}).get('available') for r in found[0].get('results',[]))
        for event in end['report']['computeEvents']:
            if not event.get('success'):failures.append(dict(frame=frame,**event))
        deferred=[r for r in records if r['kernel']=='deferred_composite']
        scattering=[r for r in records if r['kernel']=='burley_sss']
        frames.append(dict(frame=frame,allOutputsCompared=bool(complete),
            maskTargets=[r.get('outputTargets',[None,None])[1] for r in deferred if len(r.get('outputTargets',[]))==3],
            mainColorConnected=len(scattering)==1 and 1 not in scattering[0].get('nativeSeedTargets',[]) and
                dict(kind=0,target=1) in scattering[0].get('connectedInputTargets',[]),
            computeNativeSeedImages=end['report'].get('computeNativeSeedImages')))
    return dict(records=comparisons,frames=frames,failures=failures,
        allExpectedComparisonsAvailable=len(frames)==2 and frames[1]['frame']==frames[0]['frame']+1 and all(f['allOutputsCompared'] for f in frames) and not failures,
        bothTemporalMasksCompared={m for f in frames if f['allOutputsCompared'] for m in f['maskTargets']}=={4,5},
        mainColorIndependent=bool(frames) and all(f['mainColorConnected'] for f in frames),
        wholePipelineReady=False,performanceMeasured=False)


def collect():
    color.BASE=BASE;color.configure=configure;color.collect()
    reports=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        reports.append(dict(path=str(p),**summarize([json.loads(line) for line in p.open()])))
    census.write(BASE/'compute-chain-report.json',dict(runs=reports,wholePipelineReady=False,performanceMeasured=False))


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
