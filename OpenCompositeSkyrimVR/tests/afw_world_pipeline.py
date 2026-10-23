"""V252: batch the qualified pipeline in WORLD, retaining V251 rendering code."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_native_execution as capture
from afw_compact_mixed_depth import MARKER
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v252-shadow-writers'
PRIOR=BASE.parent/'v251-deferred-coordinates'
read=lambda p:json.loads(p.read_text())
def write(path,value):path.write_text(json.dumps(value,indent=2)+'\n')


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=252;capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    prior=read(PRIOR/'native-lighting-coordinates-report.json')
    assert prior['complete'] and prior['appliedCoordinateCameras']
    job=read(PRIOR/'scene-job.json')
    job.update(connectedColorPhase=3,comparisonPhase=3,
        candidateDefinition='V252 WORLD qualification of the unchanged V251 pipeline, with original independent shadow production and explicit second-frame shadow-input control')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):
        shutil.copyfile(PRIOR/name,BASE/name)
    return job


def tests():
    prepare()
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    for device in ('hardware','warp'):
        commands=[('OCUAFWCompactManifestTests.exe',[BASE/'scene-job.json',BASE.parent/'v166-depth-only-shadows/scene-job.json',BASE/f'manifest-{device}.json']),
            ('OCUAFWNativeShadowRepeatTests.exe',[PRIOR/'native-repeat-job.json',BASE/f'native-repeat-{device}.json']),
            ('OCUAFWNativeShadowRepeatTests.exe',[PRIOR/'native-repeat-job.json',BASE/f'writer-{device}.json',native])]
        # The rejected-manifest control is the one used by the existing suite.
        import afw_compact_reflection_chain as reflection
        commands[0][1][1]=reflection.SHADOW/'scene-job.json'
        for index,(name,args) in enumerate(commands):
            with (BASE/f'validation-{device}-{index}.txt').open('w') as log:
                subprocess.run([str(INPUT/'build/vs/Release'/name),device,*map(str,args)],check=True,stdout=log,stderr=subprocess.STDOUT)
    collector_tests()
    write(BASE/'tested-binaries.json',{name:sha(INPUT/'build/vs/Release'/name) for name in
        ('OCUAFWCompactManifestTests.exe','OCUAFWNativeShadowRepeatTests.exe')})


def collector_tests():
    with (BASE/'collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_world_pipeline.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'collector-tests.json',dict(passed=True,testCases=11))


def verify():
    job=prepare();old=read(PRIOR/'verification.json');previous=read(PRIOR/'scene-job.json')
    allowed={'connectedColorPhase','comparisonPhase','candidateDefinition'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in previous.items() if k not in allowed}
    assert job['connectedColorPhase']==job['comparisonPhase']==3
    assert sha(INPUT/'build/vs/Release/OpenCompositeInput.dll')==old['candidateInputSHA256']
    receipt=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else {}
    if receipt.get('status')=='deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup']))==item['sha256']
            expected=receipt['candidateInputSHA256'] if Path(item['path']).suffix=='.dll' else receipt['testIniSHA256']
            assert sha(Path(item['path']))==expected
        assert sha(MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==capture.ORIGINAL_CS
    # Runtime bytes and every prior source are frozen. Only the standalone
    # shadow test gained optional instrumentation; rerun it on both devices.
    sources=[]
    for item in old['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        source=Path(item['path'])
        if source.name!='AFWNativeShadowRepeatTests.cpp':assert sha(source)==item['sha256'],str(source)
        sources.append(source)
    assets={x['path']:x for x in old['assets']+old['reusedAssets']}
    for item in assets.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    old_binaries=read(PRIOR/'tested-binaries.json')
    for name,digest in old_binaries.items():
        if name!='OCUAFWNativeShadowRepeatTests.exe':assert sha(INPUT/'build/vs/Release'/name)==digest,name
    for name,digest in read(BASE/'tested-binaries.json').items():assert sha(INPUT/'build/vs/Release'/name)==digest
    assert read(BASE/'collector-tests.json')==dict(passed=True,testCases=11)
    for device in ('hardware','warp'):
        m=read(BASE/f'manifest-{device}.json');assert m['passed'] and not m['debugWarnings'] and m['manifestSHA256']==sha(BASE/'scene-job.json')
        assert m['deferredCoordinatePolicyTested'] and m['createdDeferredCoordinateShaders']==2
        r=read(BASE/f'native-repeat-{device}.json');assert r['passed'] and not r['debugWarnings'] and r['immutableIdenticalInputs']
        w=read(BASE/f'writer-{device}.json');assert w['passed'] and not w['debugWarnings'] and w['originalRecipesReproduced']
        assert len(w['results'])==2
        for eye in w['results']:
            assert eye['conflictingWriterPixels']>0 and eye['maxWriters']>1
            assert all(v['changedPixels']>0 and v['atConflictingWriters']==v['changedPixels'] for v in eye['nativeRepeats'])
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);snapshots=[]
    sources += [INPUT/'tests/AFWShadowWriterAudit.h',Path(__file__),Path(__file__).with_name('test_afw_world_pipeline.py')]
    for p in sorted(set(sources)):
        dst=folder/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    local=[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','tested-binaries.json','collector-tests.txt','collector-tests.json')]
    local += [BASE/f'{name}-{device}.json' for device in ('hardware','warp') for name in ('manifest','native-repeat','writer')]
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=snapshots,
        assets=[dict(path=str(p),sha256=sha(p)) for p in local],reusedAssets=list(assets.values()),
        previousVerification=dict(path=str(PRIOR/'verification.json'),sha256=sha(PRIOR/'verification.json')),
        candidateInputSHA256=old['candidateInputSHA256'],jobSHA256=sha(BASE/'scene-job.json'),
        unchangedRuntime=True,reusedRegressionBinaries=len(old_binaries)-1,wholePipelineReady=False,performanceMeasured=False))
    print('V252 verified: unchanged V251 runtime; WORLD selection; native shadow conflicts proven on hardware/WARP.')


def deploy():
    configure();assert not MARKER.exists(),'An earlier scene marker is still armed'
    capture.deploy()
    path=BASE/'deployment.json';receipt=read(path)
    receipt['created'].append(str(MARKER));receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',
        connectedFrame=False,performanceMeasured=False)
    write(path,receipt)
    shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json')
    print('V252 WORLD test armed; Skyrim was not launched.')


REQUIRED={
    'native_reflection_batch_end':{'normal_downsample','ssr_raytrace','ssr_blur_h','ssr_blur_v'},
    'native_volumetric_batch_end':{'volumetric_apply','volumetric_blur_h','volumetric_blur_v','volumetric_composite'},
    'native_hdr_batch_end':{'hdr_color','hdr_luminance','hdr_reduce_28','hdr_reduce_29','hdr_reduce_30','hdr_adapt','bloom_vertical','bloom_horizontal'},
    'native_terminal_batch_end':{'tonemap','fullscreen_vr','ui_composite'},
    'native_water_control_end':{'water_material','water_blend'},
}


def exact_batch(row,names,eyes=(0,1)):
    stages=row.get('results',[])
    return (len(stages)==len(names) and {s.get('stage') for s in stages}==names and
        row.get('report',{}).get('failure')=='' and all(s.get('captured') is True and s.get('programs') and
        len(s.get('results',[]))==(2*len(eyes) if s.get('stage')=='water_blend' else len(eyes)) and
        {(x.get('eye'),x.get('output')) for x in s['results']}=={(eye,output) for eye in eyes for output in ((0,1) if s.get('stage')=='water_blend' else (0,))} and
        all(x.get('available') is True and x.get('comparison',{}).get('available') is True and
            x['comparison'].get('changedBytes')==0 for x in s['results']) for s in stages))


def analyze(rows,execution_complete,eyes=(0,1)):
    rows=list(rows)
    groups={};duplicates=[];ends={};headers=[]
    for run,row in rows:
        if row.get('event')=='header':headers.append(row)
        key=run,row.get('frame')
        if row.get('event')=='frame_end' and row.get('colorFrame') is True:ends[key]=row
        if row.get('event') in {*REQUIRED,'native_lighting_audit_end','native_water_control_end','native_coordinate_depth_end','depth_stream_end','native_forward_materials_end'}:
            events=groups.setdefault(key,{})
            if row['event'] in events:duplicates.append((key,row['event']))
            events[row['event']]=row
    complete=execution_complete and len(ends)==2 and not duplicates;frames=[]
    for key,end in sorted(ends.items()):
        values=groups.get(key,{})
        batches={event:exact_batch(values.get(event,{}),names,eyes) for event,names in REQUIRED.items()}
        lighting=values.get('native_lighting_audit_end',{});stages=lighting.get('results',[])
        lighting_exact=(lighting.get('report',{}).get('failure')=='' and bool(stages) and {s.get('stage') for s in stages}<={'burley_sss','deferred_composite'} and
            len(stages)==len({s.get('stage') for s in stages}) and
            any(s.get('stage')=='deferred_composite' for s in stages) and all(s.get('captured') is True and
            len(s.get('results',[]))==(len(eyes) if s['stage']=='burley_sss' else 3*len(eyes)) and
            {(x.get('eye'),x.get('output')) for x in s['results']}=={(eye,output) for eye in eyes for output in range(1 if s['stage']=='burley_sss' else 3)} and
            all(x.get('available') is True and x.get('comparison',{}).get('available') is True and x['comparison'].get('changedBytes')==0 and
                (x.get('output')!=2 or x['comparison'].get('motionVectorDifference',{}).get('compactNonfinitePixels')==x['comparison'].get('motionVectorDifference',{}).get('nativeNonfinitePixels')==0) for x in s['results']) for s in stages))
        depth=values.get('native_coordinate_depth_end',{});z=depth.get('results',[])
        depth_exact=(len(z)==len(eyes) and {x.get('eye') for x in z}==set(eyes) and all(x.get('comparison',{}).get('changedBytes')==0 for x in z))
        fwd=values.get('native_forward_materials_end',{});matched=fwd.get('matchedHDRResults',[])
        owned_inputs=(depth.get('report',{}).get('materialNativeScreenInputBindings')=={} and
            depth.get('report',{}).get('forwardNativeScreenInputBindings')=={})
        forward_exact=(fwd.get('matchedStartingColors') is True and fwd.get('owner',{}).get('failure')=='' and
            fwd.get('owner',{}).get('nativeColorSeeds')==0 and len(matched)==len(eyes) and {x.get('eye') for x in matched}==set(eyes) and
            all(x.get('comparison',{}).get('available') is True and x['comparison'].get('changedBytes')==0 for x in matched))
        stream=values.get('depth_stream_end',{}).get('report',{})
        good=(end.get('phase')==end.get('colorPhase')==3 and all(batches.values()) and lighting_exact and depth_exact and forward_exact and owned_inputs and
            stream.get('failures')=={} and stream.get('ownedDepthFailed') is False and stream.get('mainValid') is True and stream.get('ownedMainDepth') is True)
        complete &= good
        frames.append(dict(run=key[0],frame=key[1],coverage=bool(good),batches=batches,lightingExact=lighting_exact,depthExact=depth_exact,forwardExact=forward_exact,ownedMaterialInputs=owned_inputs,
            actualNativePostDifferences=[dict(stage=r.get('pass'),pixels=[x.get('comparison',{}).get('changedPixels') for x in r.get('results',[])])
                for run,r in rows if run==key[0] and r.get('frame')==key[1] and r.get('event')=='connected_post']))
    return dict(complete=bool(complete),frames=frames,duplicates=duplicates,wholePipelineReady=False,performanceMeasured=False,
        note='WORLD same-input stage checks. Native shadow write conflicts and their history propagation remain separate from matched-input correctness.')


def collect():
    configure();capture.collect()
    report=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    result=analyze(rows,bool(report['runs']) and all(r['sampledPhasesComplete'] for r in report['runs']))
    expected=read(BASE/'scene-job.json')['deferredCoordinateProgram']['cameras']
    headers=[r for _,r in rows if r.get('event')=='header']
    result['appliedCoordinateCameras']=bool(headers) and all(r.get('deferredCoordinateCameras')==expected for r in headers)
    result['complete'] &= result['appliedCoordinateCameras']
    write(BASE/'world-pipeline-report.json',result);print('V252 WORLD matched pipeline:',result['complete'])


def restore():configure();capture.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('prepare','tests','collector_tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
