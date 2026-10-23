"""V267: seal finished single-eye images, with world color separate from UI."""
import argparse
import hashlib
import struct
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_history_sequence as history
import afw_burley_native_coordinates as regression
import afw_native_execution as capture
from afw_compact_mixed_depth import MARKER
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v267-owned-warp'
PRIOR=BASE.parent/'v266-utility-depth'
EFFECT=BASE.parent/'v262-native-effects'
GEOMETRY=BASE.parent/'v255-selected-eye'
read=history.read
write=history.write
CHANGED=set("AFWImageComparison.h AFWNativeScreenPass.h AFWNativeScreenAudit.h AFWNativeScreenShadows.h AFWNativeCoordinateDepth.h AFWCompactConnectedCompute.h AFWFinishedFrameOutput.h AFWFinishedFrameTests.cpp AFWCompactAlphaHistory.h AFWCompactExposureHistory.h AFWCompactVolumetricHistory.h AFWCompactWaterHistory.h AFWCompactSceneInputs.h AFWCompactDepthStream.h AFWCompactSceneTrial.h AFWCompactManifestTests.cpp CMakeLists.txt".split())
CHANGED |= {'AFWFinishedFrameCamera.h','AFWFinishedFrameWarp.h','AFWFinishedWarpTests.cpp','AFWFinishedEyeWorld.h','AFWFinishedEyeFrame.h','afw_utility_depth.py','test_afw_utility_depth.py'}


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=267;capture.verify=verify


NATIVE=Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])


SHADERS=ROOT/'OpenCompositeSkyrimVR/tests/fixtures/finished-eye'


def compile():
    BASE.mkdir(exist_ok=True)
    write(BASE/'compile.json',dict(compileSource=str(SHADERS)))
    with (BASE/'shader-build.txt').open('w') as log:
        subprocess.run(['cmake','--build',str(INPUT/'build/vs'),'--config','Release','--target','OCUAFWFinishedWarpTests','OCUAFWFinishedWorldTests','--parallel','4'],check=True,stdout=log,stderr=subprocess.STDOUT)
    binary=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
    with (BASE/'shader-compile.txt').open('w') as log:
        subprocess.run([str(binary),'hardware',str(BASE/'compile.json'),str(BASE/'shaders')],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'shader-proof.json',dict(compilerSHA256=sha(binary),sources={n:sha(SHADERS/n) for n in ('mesh.hlsl','gather.hlsl')},programs=read(BASE/'shaders/programs.json')))


def warp_programs():
    proof=read(BASE/'shader-proof.json')
    assert proof['compilerSHA256']==sha(INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe')
    assert proof['sources']=={n:sha(SHADERS/n) for n in ('mesh.hlsl','gather.hlsl')}
    assert [p['entry'] for p in proof['programs']]==['ScatterSeeds','GatherSeeds','Resolve','BuildSourceCameraMotion']
    for p in proof['programs']:assert sha(Path(p['path']))==p['sha256']
    return proof['programs']


def prepare():
    BASE.mkdir(exist_ok=True);proof=read(PRIOR/'selected-eye-report.json');assert proof['complete']
    job=read(PRIOR/'scene-job.json')
    job.update(finishedWorldWarp=True,finishedWarpPrograms=warp_programs(),
        candidateDefinition='V267 offscreen warp consumes private finished real-eye world/depth/motion directly; no native target input, no game postprocessing after warp')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    shutil.copyfile(PRIOR/'utility-failure-fixture.json',BASE/'utility-failure-fixture.json')
    write(BASE/'design.json',dict(previousQualification=str(PRIOR/'selected-eye-report.json'),
        finishedWorldWarp=True,sourceLayout='private_single_eye',nativeTargetInputs=0,uiInputs=0,
        playerMode='current_source_unsegmented',displayed=False,wholePipelineReady=False,performanceMeasured=False))
    return job


def tests():
    compile();prepare();folder=BASE.parent/'v267-regression';folder.mkdir(exist_ok=True)
    def prep_regression():
        job=read(BASE/'scene-job.json');write(folder/'scene-job.json',job)
        for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,folder/name)
        return job
    shader_prior=BASE.parent/'v253-burley-coordinates'
    shutil.copytree(shader_prior/'lighting-overlay',folder/'lighting-overlay',dirs_exist_ok=True)
    regression.BASE=folder;regression.prepare=prep_regression;regression.tests()
    finish_tests()


def resume():
    prepare();folder=BASE.parent/'v267-regression'
    ids=read(folder/'tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    assert len(read(folder/'test-commands.json'))==46
    finish_tests()


def finish_tests():
    with (BASE/'boundary-build.txt').open('w') as log:
        subprocess.run(['cmake','--build',str(INPUT/'build/vs'),'--config','Release','--target','OCUAFWQuerySwapTests','OCUAFWSelectedGeometryReplay','OCUAFWNativeMirrorTests','OCUAFWQueryBoundaryProbe','OCUAFWTemporalEyeTests','OCUAFWFinishedFrameTests','OCUAFWUtilityDepthTests','--parallel','4'],check=True,stdout=log,stderr=subprocess.STDOUT)
    boundaries=[]
    import time
    for device in ('hardware','warp'):
        for exe,label,args in (
            ('OCUAFWQuerySwapTests.exe','query-swap',[]),
            ('OCUAFWSelectedGeometryReplay.exe','geometry-state',[GEOMETRY/'geometry-failure-fixture.json']),
            ('OCUAFWSelectedGeometryReplay.exe','effect-state',[EFFECT/'effect-failure-fixture.json']),
            ('OCUAFWTemporalEyeTests.exe','temporal-eye',[NATIVE]),
            ('OCUAFWSelectedGeometryReplay.exe','utility-state',[BASE/'utility-failure-fixture.json']),
            ('OCUAFWUtilityDepthTests.exe','utility-depth',[BASE/'scene-job.json']),
            ('OCUAFWFinishedFrameTests.exe','finished-output',[]),
            ('OCUAFWNativeMirrorTests.exe','native-mirror',[BASE/f'mirror-scratch-{device}-{time.time_ns()}'])):
            out=BASE/f'{label}-{device}.json';binary=INPUT/'build/vs/Release'/exe
            with out.with_suffix('.txt').open('w') as log:
                subprocess.run([str(binary),device,*map(str,args),str(out)],check=True,stdout=log,stderr=subprocess.STDOUT)
            assert read(out)['passed']
            boundaries.append(dict(binary=exe,binarySHA256=sha(binary),device=device,output=str(out),sha256=sha(out)))
    groups=('enter_leave,get_predication,get_shader,get_state,get_viewports,zero_binding,clear_state',
            'flush,map,get_data,get_data_no_flush,bindings,draw,dispatch',
            'clear_rtv,clear_uav,copy,update,swap_state,execute_list,draw_stress')
    binary=INPUT/'build/vs/Release/OCUAFWQueryBoundaryProbe.exe'
    for device in ('hardware','warp'):
        for index,group in enumerate(groups):
            out=BASE/f'matrix-{device}-{index}.json'
            with out.with_suffix('.txt').open('w') as log:
                subprocess.run([str(binary),device,str(out),group],check=True,stdout=log,stderr=subprocess.STDOUT)
            assert len(read(out))==7
            boundaries.append(dict(binary=binary.name,binarySHA256=sha(binary),device=device,output=str(out),sha256=sha(out)))
    write(BASE/'boundary-tests.json',dict(passed=True,commands=boundaries))
    commands=[]
    for device in ('hardware','warp'):
        for mask in (1,2):
            for exe,label in (('OCUAFWCompactHDRTests.exe','hdr'),('OCUAFWCompactVolumetricTests.exe','volume')):
                out=BASE/f'{label}-{mask}-{device}.json'
                args=[str(INPUT/'build/vs/Release'/exe),device,str(BASE/'scene-job.json'),str(out),str(mask)]
                with out.with_suffix('.log').open('w') as log:subprocess.run(args,check=True,stdout=log,stderr=subprocess.STDOUT)
                result=read(out);assert result['passed'] and result['debugWarnings']==0 and result['activeEyeMask']==mask
                commands.append(dict(binary=exe,device=device,eyeMask=mask,output=str(out),sha256=sha(out)))
    with (BASE/'collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_selected_eye.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    with (BASE/'depth-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_selected_depth_copy.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    with (BASE/'water-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_selected_water.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    with (BASE/'effect-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_owned_warp.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    with (BASE/'legacy-reduced-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_reduced_readback.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    warp_tests()
    write(BASE/'selected-tests.json',dict(passed=True,commands=commands))


def warp_tests():
    reports=[]
    for device in ('hardware','warp'):
        job=BASE/('saved-inputs.json' if device=='hardware' else 'small-inputs.json')
        output=BASE/f'consumer-{device}'
        binary=INPUT/'build/vs/Release/OCUAFWFinishedWarpTests.exe'
        with (BASE/f'consumer-{device}.txt').open('w') as log:
            subprocess.run([str(binary),device,str(job),str(output)],check=True,stdout=log,stderr=subprocess.STDOUT)
        result=read(output/'result.json');assert result['passed'] and result['debugWarnings']==0 and len(result['results'])==2
        reports.append(dict(output=str(output/'result.json'),sha256=sha(output/'result.json'),binary=binary.name,binarySHA256=sha(binary)))
        binary=INPUT/'build/vs/Release/OCUAFWFinishedWorldTests.exe';output=BASE/f'world-{device}'
        with (BASE/f'world-{device}.txt').open('w') as log:
            subprocess.run([str(binary),'synthetic',str(output),str(SHADERS/'mesh.hlsl'),device],check=True,stdout=log,stderr=subprocess.STDOUT)
        assert read(output/'result.json')['complete']
        reports.append(dict(output=str(output/'result.json'),sha256=sha(output/'result.json'),binary=binary.name,binarySHA256=sha(binary)))
    write(BASE/'warp-tests.json',dict(passed=True,reports=reports))


def water_input_ownership(rows,eye_mask):
    active=[eye for eye in (0,1) if eye_mask & (1<<eye)]
    rows=list(rows)
    completed={(run,row.get('frame')) for run,row in rows if row.get('event')=='frame_end' and row.get('colorFrame') and row.get('phase')==3}
    reports=[row.get('report',{}).get('waterInputs',{}) for run,row in rows if row.get('event')=='depth_stream_end' and (run,row.get('frame')) in completed]
    valid=len(reports)==4 and all(r.get('activeEyeMask')==eye_mask and not r.get('failed',True)
        and r.get('copies',0)>0 and r.get('materialDraws',0)>0 and r.get('readyMaterialDraws')==r.get('materialDraws')
        and len(r.get('snapshotImagesPerEye',[]))==2
        and all((count>0 if eye in active else count==0) for eye,count in enumerate(r['snapshotImagesPerEye'])) for r in reports)
    return dict(waterInputOwnership=valid)


def depth_copy_ownership(rows,eye_mask):
    active=[eye for eye in (0,1) if eye_mask & (1<<eye)]
    rows=list(rows)
    completed={(run,row.get('frame')) for run,row in rows if row.get('event')=='frame_end' and row.get('colorFrame') and row.get('phase')==3}
    reports=[row.get('report',{}) for run,row in rows if row.get('event')=='depth_stream_end' and (run,row.get('frame')) in completed]
    valid=len(reports)==4 and all(r.get('activeEyeMask')==eye_mask and not r.get('ownedDepthFailed',True)
        and r.get('ownedDepthCopies',0)>0 and len(r.get('sampledDepthImageCounts',[]))==2
        and all((count>0 if eye in active else count==0) for eye,count in enumerate(r['sampledDepthImageCounts'])) for r in reports)
    return dict(depthCopyOwnership=valid)


def query_coverage(rows,phase=3):
    starts={};ends={}
    for run,row in rows:
        key=(run,row.get('frame'))
        if row.get('phase')!=phase:continue
        if row.get('event')=='query_checkpoint' and row.get('boundary')=='frame_begin':starts[key]=row.get('state',{})
        if row.get('event')=='frame_end' and row.get('colorFrame'):ends[key]=row.get('queryState',{})
    states=list(starts.values())+list(ends.values())
    known=lambda s:s.get('tracked') and s.get('entriesKnown') and not s.get('uncertain',True) and not s.get('failed',True) and s.get('entryPreparations')==1+s.get('stateSwaps',0)+s.get('protectionChanges',0)
    lists=max((s.get('commandLists',0) for s in states),default=0)
    return dict(queryCoverage=bool(starts) and starts.keys()==ends.keys() and all(known(s) for s in states) and lists>0,
                entryPreparations=max((s.get('entryPreparations',0) for s in states),default=0),commandLists=lists,contextStateSwaps=max((s.get('stateSwaps',0) for s in states),default=0))


def ownership(rows,execution_complete,phase=3):
    if phase not in (3,4):raise ValueError("capture phase must be world or menu")
    rows=list(rows);headers=[row for _,row in rows if row.get('event')=='header']
    ends=[(run,row) for run,row in rows if row.get('event')=='frame_end' and row.get('colorFrame') and row.get('phase')==phase]
    keys=[(run,row['frame']) for run,row in ends]
    header_ok=bool(headers) and all(row.get('captureReferenceControls') is False for row in headers) and all(row.get('alternateRealEyes') is True and row.get('historyEyePolicy')=='previous_real_eye' and row.get('nativeMaterialPrograms')==24 and row.get('activeEyeMask')==1 for row in headers)
    consecutive=len(keys)==4 and len(set(keys))==4 and len({key[0] for key in keys})==1 and all(b[1]==a[1]+1 for a,b in zip(keys,keys[1:]))
    complete=execution_complete and header_ok and consecutive and all(h.get('captureImageComparisons') is False for h in headers)
    frames=[];witnesses=[];histories=[]
    for index,(run,end) in enumerate(ends):
        frame=end['frame'];eye=index%2;mask=1<<eye
        selected=[row for owner,row in rows if owner==run and row.get('frame')==frame]
        def one(event):
            found=[row for row in selected if row.get('event')==event]
            return found[0] if len(found)==1 else {}
        stream=one('depth_stream_end').get('report',{})
        reports=[one(event).get('report',{}) for event in ('depth_stream_end','native_coordinate_depth_end','native_screen_shadows_end')]
        owned=all(report.get('activeEyeMask')==mask for report in reports) and end.get('activeEyeMask')==mask
        for event in history.world.REQUIRED:
            if len([r for r in selected if r.get('event')==event])!=1:owned=False
        for row in selected:
            if row.get('event') in history.world.REQUIRED:
                p=row.get('producer',{});owned &= p.get('enabled') is True and p.get('report',{}).get('activeEyeMask')==mask
                owned &= p.get('report',{}).get('failure')=='' and p.get('report',{}).get('imageComparisons') is False
                stages=p.get('stages',[])
                owned &= {s.get('stage') for s in stages}==history.world.REQUIRED[row['event']]
                for stage in stages:
                    owned &= stage.get('cameraDraws',0)==stage.get('draws',0) and stage.get('cameraDispatches',0)==stage.get('dispatches',0)
        depth=stream.get('sampledDepthImageCounts',[]);water=stream.get('waterInputs',{});water_images=water.get('snapshotImagesPerEye',[])
        owned &= len(depth)==2 and depth[eye]>0 and depth[1-eye]==0 and not stream.get('ownedDepthFailed',True) and stream.get('ownedDepthCopies',0)>0
        owned &= water.get('activeEyeMask')==mask and not water.get('failed',True) and water.get('copies',0)>0 and water.get('materialDraws',0)>0 and water.get('materialDraws')==water.get('readyMaterialDraws')
        owned &= len(water_images)==2 and water_images[eye]>0 and water_images[1-eye]==0
        owned &= stream.get('failures')=={} and stream.get('mainValid') is True
        owned &= end.get('readbackBytes')==0 and end.get('captureImageComparisons') is False
        work=end.get('diagnosticWorkWallMs',{})
        owned &= set(work)=={'begin','commands','operations','end'} and all(isinstance(v,(int,float)) and v>=0 for v in work.values())
        owned &= isinstance(end.get('diagnosticFrameWallMs'),(int,float)) and end['diagnosticFrameWallMs']>=0
        motions=[r for r in selected if r.get('event')=='connected_compute' and r.get('motionCoverageRequired')]
        owned &= bool(motions) and all(r.get('motionCoverageComplete') is True and r.get('imageComparisons') is False and len(r.get('motionValidity',[]))==1 and r['motionValidity'][0].get('eye')==eye and r['motionValidity'][0].get('available') is True and r['motionValidity'][0].get('nonfinitePixels')==0 for r in motions)
        valid_history={}
        for event in history.HISTORY_EVENTS:
            row=one(event);h=row.get('history',{})
            valid_history[event]=row.get('success') is True and h.get('committed') is True and not h.get('failed',False) and h.get('activeEyeMask')==mask and h.get('historyPolicy')=='previous_real_eye' and h.get('bootstrap')==(index==0) and h.get('ready')==(index>0) and h.get('previousFrame')==(None if index==0 else frame-1) and h.get('sourceEye')==(None if index==0 else 1-eye)
        private=stream.get('nativeDepthSeeded') is False and stream.get('computeNativeSeedImages')==0 and stream.get('nativeRetainedColorSeeds')==0
        if index:private &= stream.get('nativeColorInputSeeds')==0 and all(stream.get(name,0)>0 for name in ('alphaHistoryImports','exposureHistoryImports','ownedHistoryImageImports','waterHistoryImports'))
        temporal=end.get('previousEyeConstants',{})
        constants=temporal.get('failure')=='' and temporal.get('gpuReadback') is False and (temporal.get('fields',0)>0 if index else temporal.get('fields')==0) and end.get('previousRealEye')==(None if index==0 else 1-eye)
        shadow=reports[2]
        private &= shadow.get('diagnosticNativeMaterialControl') is False and shadow.get('nativeMaterialControlReads')==0 and shadow.get('failure')==''
        witnesses.append(dict(frame=frame,eye=eye,owned=bool(owned),retargetedConstants=bool(constants),privateInputs=bool(private),temporal=temporal))
        histories.append(dict(frame=frame,histories=valid_history))
        complete &= owned and constants and private and all(valid_history.values())
    query=query_coverage(rows,phase);complete &= query['queryCoverage']
    return dict(complete=bool(complete),consecutiveFrames=bool(consecutive),headerPolicy=header_ok,
        frames=sorted(frames,key=lambda row:row['frame']),ownershipWitnesses=witnesses,historyFrames=histories,**query,
        wholePipelineReady=False,performanceMeasured=False,
        pixelEquivalenceMeasured=False,note='Reduced-readback capture; no new pixel-equivalence or performance claim.')


def analyze(rows,execution_complete,phase=3):
    import afw_finished_output as finished
    rows=list(rows);result=ownership(rows,execution_complete,phase)
    boundaries=finished.output_boundary(rows,result['ownershipWitnesses'])
    result['finishedOutputBoundary']=boundaries['finishedOutputBoundary']
    result['finishedOutputs']=boundaries['finishedOutputs']
    result['complete'] &= boundaries['finishedOutputBoundary']
    result['diagnosticWorkWallMs']=[r.get('diagnosticWorkWallMs') for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    controls=[]
    completed={(run,row.get('frame')) for run,row in rows if row.get('event')=='frame_end' and row.get('colorFrame') and row.get('phase')==phase}
    for run,row in rows:
        if row.get('event')!='depth_stream_end' or (run,row.get('frame')) not in completed:continue
        report=row.get('report',{})
        for name in ('nativeHDRSampling','nativeTerminalSampling','nativeVolumetricSampling'):
            control=report.get(name,{}).get('control',{})
            controls.append(control.get('referenceEnabled') is False and control.get('allocatedBytes')==0 and control.get('failure')=='')
    result['referenceControlsOmitted']=len(controls)==12 and all(controls)
    result['complete'] &= result['referenceControlsOmitted']
    warps=[row for _,row in rows if row.get('event')=='finished_frame_warp']
    headers=[row for _,row in rows if row.get('event')=='header']
    valid=bool(headers) and all(h.get('finishedWorldWarp') is True for h in headers) and len(warps)==4
    ends=[row for _,row in rows if row.get('event')=='frame_end' and row.get('colorFrame')]
    for index,row in enumerate(warps):
        valid &= index<len(ends) and row.get('frame')==ends[index]['frame']
        valid &= row.get('ready') is True and row.get('sourceEye')==index%2 and row.get('targetEye')==1-index%2
        valid &= row.get('sourceLayout')=='private_single_eye' and row.get('nativeTargetInputs')==0 and row.get('compositedColorInputs')==0 and row.get('uiInputs')==0
        valid &= row.get('postProcessingAfterWarp') is False and row.get('displayed') is False
        valid &= row.get('camera',{}).get('ready') is True and row.get('camera',{}).get('gpuReadback') is False
        valid &= row.get('historyUsed')==(index>0)
    result['privateWarpBoundary']=bool(valid);result['warps']=warps;result['complete'] &= bool(valid)

    result['diagnosticFrameWallMs']=[r.get('diagnosticFrameWallMs') for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    return result


def verify():
    job=prepare();old=read(PRIOR/'verification.json');prior=read(PRIOR/'scene-job.json')
    allowed={'candidateDefinition','finishedWorldWarp','finishedWarpPrograms'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in prior.items() if k not in allowed}
    assert job['nativeMaterialPrograms']==prior['nativeMaterialPrograms']
    assert job['finishedWorldWarp'] is True and job['finishedWarpPrograms']==warp_programs()
    assert job['captureReferenceControls'] is False and job['nativeScreenShadowAudit'] is False and job['nativeForwardMatchedAudit'] is False
    assert job['executionEyeMask']==1 and job['alternateRealEyes'] is True and (job['width'],job['height'])==(7294,3647)
    receipt=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else {}
    if receipt.get('status')=='deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup']))==item['sha256']
            expected=receipt['candidateInputSHA256'] if Path(item['path']).suffix=='.dll' else receipt['testIniSHA256']
            assert sha(Path(item['path']))==expected
        assert sha(MARKER)==sha(BASE/'scene-job.json')
    else:baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==capture.ORIGINAL_CS
    sources=[]
    for item in old['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        p=Path(item['path'])
        if p.name not in CHANGED:assert sha(p)==item['sha256'],str(p)
        sources.append(p)
    assets={x['path']:x for x in old['assets']+old['reusedAssets']}
    for item in assets.values():assert sha(Path(item['path']))==item['sha256'],item['path']
    folder=BASE.parent/'v267-regression';ids=read(folder/'tested-binaries.json')
    assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in ids}
    warp_proof=read(BASE/'warp-tests.json');assert warp_proof['passed'] and len(warp_proof['reports'])==4
    for item in warp_proof['reports']:
        assert sha(Path(item['output']))==item['sha256'] and sha(INPUT/'build/vs/Release'/item['binary'])==item['binarySHA256']
    assert len(read(folder/'test-commands.json'))==46
    boundary=read(BASE/'boundary-tests.json');assert boundary['passed'] and len(boundary['commands'])==22
    for command in boundary['commands']:
        assert sha(INPUT/'build/vs/Release'/command['binary'])==command['binarySHA256']
        assert sha(Path(command['output']))==command['sha256'] 
        if command['binary']!='OCUAFWQueryBoundaryProbe.exe':assert read(Path(command['output']))['passed']
    for device in ('hardware','warp'):
        cases=read(BASE/f'query-swap-{device}.json')['cases'];assert len(cases)==16
        for case in cases:
            assert not any(case[phase]['uncertain'] or case[phase]['failed'] or not case[phase]['entriesKnown'] for phase in ('before','beforeList','afterList','inside','restored','after'))
            assert case['inside']['activeQueries']==case['restored']['activeQueries']==2 and case['after']['activeQueries']==0
        for case in cases:
            assert case['afterList']['commandLists']==case['beforeList']['commandLists']+1
            assert case['afterList']['activeQueries']==2 and case['querySamples']==4096
        startup=read(BASE/f'query-swap-{device}.json')['startup']
        assert len(startup)==22 and all(not row['state']['uncertain'] and not row['state']['failed'] for row in startup)
        assert {case['restoreContextState'] for case in cases}=={0,1}
        for index in range(3):
            matrix=read(BASE/f'matrix-{device}-{index}.json');assert len(matrix)==7
            for row in matrix:
                assert row['guarded']
                for step in row['steps']:
                    state=step['queryState']
                    assert state['tracked'] and state['entriesKnown'] and not state['uncertain'] and not state['failed']
                    assert state['entryPreparations']==1+state['stateSwaps']+state['protectionChanges']
        mirror=read(BASE/f'native-mirror-{device}.json')
        assert mirror['debugWarnings']==0 and mirror['commandListCoverage'] and mirror['commandListCallbacks']==2
    proof=read(BASE/'selected-tests.json');assert proof['passed'] and len(proof['commands'])==8
    for command in proof['commands']:
        result=read(Path(command['output']));assert sha(Path(command['output']))==command['sha256']
        assert result['passed'] and result['activeEyeMask']==command['eyeMask'] and result['debugWarnings']==0
    for device in ('hardware','warp'):
        manifest=read(folder/f'manifest-{device}.json')
        assert manifest['reducedCapturePolicyTested'] and manifest['referenceCapturePolicyTested'] and manifest['finishedWarpPolicyTested']
        utility=read(BASE/f'utility-depth-{device}.json');assert utility['cases']==66 and len(utility['variants'])==11 and utility['exactDepthStencil'] and utility['debugWarnings']==0
        assert read(BASE/f'utility-state-{device}.json')['nativeMaterialIdentityTested']
        assert manifest['nativeMaterialBankTested'] and manifest['createdNativeMaterialShaders']==48 and manifest['alternatingHistoryPolicyTested']
        assert read(BASE/f'effect-state-{device}.json')['nativeMaterialIdentityTested']
        assert all(read(BASE/f'finished-output-{device}.json')[k] for k in ('passed','deferredSnapshots','finiteMotionGate','readbackPolicy','referencePolicy'))
        assert read(BASE/f'temporal-eye-{device}.json')['passed'] and read(BASE/f'temporal-eye-{device}.json')['alternatingHistoryFrames']==8
        scene=read(folder/f'scene-{device}.json');assert scene['selectedDepthCopyTested'] and scene['selectedUIClearTested']
        water=read(folder/f'water-inputs-{device}.json');assert water['passed'] and len(water['selectedEyes'])==4
        for row in water['selectedEyes']:
            report=row['report'];eye=row['eye']
            assert report['activeEyeMask']==1<<eye and not report['failed'] and report['readyMaterialDraws']==2
            assert report['snapshotImagesPerEye'][eye]==1 and report['snapshotImagesPerEye'][1-eye]==0
    live=[BASE/'compile.json',BASE/'shader-proof.json',BASE/'utility-failure-fixture.json',PRIOR/'selected-eye-report.json',GEOMETRY/'geometry-failure-fixture.json',EFFECT/'effect-failure-fixture.json',BASE/'design.json']+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    sources += [Path(__file__).with_name('test_afw_owned_warp.py'),INPUT/'tests/AFWUtilityDepthTests.cpp',Path(__file__).with_name('test_afw_reduced_readback.py'),Path(__file__).with_name('test_afw_finished_output.py'),Path(__file__).with_name('test_afw_rolling_history.py'),Path(__file__).with_name('test_afw_selected_water.py'),Path(__file__).with_name('test_afw_selected_depth_copy.py'),INPUT/'src/AFWFinishedFrameOutput.h',INPUT/'tests/AFWFinishedFrameTests.cpp',INPUT/'src/AFWPreviousEyeConstants.h',INPUT/'tests/AFWTemporalEyeTests.cpp',INPUT/'tests/AFWQueryBoundaryProbe.cpp',INPUT/'src/AFWContextCommandListObserver.h',INPUT/'CMakeLists.txt',INPUT/'tests/AFWSelectedGeometryReplay.cpp',INPUT/'tests/AFWQuerySwapTests.cpp',Path(__file__)]
    sources += [ROOT/'OpenCompositeSkyrimVR/tests/AFWFinishedEyeWorldTests.cpp',SHADERS/'mesh.hlsl',SHADERS/'gather.hlsl']
    sources += [INPUT/'src/AFWFinishedFrameCamera.h',INPUT/'src/AFWFinishedFrameWarp.h',INPUT/'tests/AFWFinishedWarpTests.cpp',ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeWorld.h',ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyeFrame.h']
    sources += [INPUT/'src'/name for name in ('AFWImageComparison.h','AFWNativeScreenPass.h','AFWNativeScreenAudit.h','AFWNativeScreenShadows.h','AFWNativeCoordinateDepth.h','AFWCompactConnectedCompute.h')]
    snapshot=BASE/'source-snapshots';snapshot.mkdir(exist_ok=True);snapshots=[]
    for p in sorted(set(sources)):
        dst=snapshot/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assert all('OK' in (BASE/name).read_text() for name in ('depth-collector-tests.txt','water-collector-tests.txt','effect-collector-tests.txt','legacy-reduced-tests.txt'))
    local=[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','selected-tests.json','collector-tests.txt','depth-collector-tests.txt','water-collector-tests.txt','effect-collector-tests.txt','legacy-reduced-tests.txt')]
    fixture=read(BASE/'utility-failure-fixture.json')
    local += [Path(p['path']) for p in warp_programs()]
    local += [Path(b['capturePath']) for stage in ('vs','ps') for b in fixture['state'][stage]['bindings'] if 'capturePath' in b]
    for fixture_name in ('saved-inputs.json','small-inputs.json'):
        fixture=read(BASE/fixture_name)
        for frame in fixture['frames']:
            for name in ('vertex','camera','world','composite','depth','motion','ui'):
                item=frame[name];assert sha(Path(item['path']))==item['sha256'];local.append(Path(item['path']))
    local += [BASE/'warp-tests.json',BASE/'saved-inputs.json',BASE/'small-inputs.json']+[Path(x['output']) for x in warp_proof['reports']]
    local+=list(folder.glob('*.json'))+[Path(c['output']) for c in proof['commands']]+[BASE/'boundary-tests.json']+[Path(c['output']) for c in boundary['commands']]
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=snapshots,
        assets=[dict(path=str(p),sha256=sha(p)) for p in local+live],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V267 verified: direct private-frame warp and native camera metadata; rendering regression passed.')


def deploy():
    configure();assert not MARKER.exists();capture.deploy()
    path=BASE/'deployment.json';receipt=read(path);receipt['created'].append(str(MARKER))
    receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',connectedFrame=False,performanceMeasured=False)
    write(path,receipt);shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json');print('V267 reduced-readback capture armed; Skyrim was not launched.')


def collect():
    configure();capture.collect();execution=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    deferred_ok=merge_deferred_files(rows)
    result=analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']))
    result['deferredFilesComplete']=deferred_ok;result['complete'] &= deferred_ok
    headers=[r for _,r in rows if r.get('event')=='header'];job=read(BASE/'scene-job.json')
    for name in ('burley','deferred'):
        result[f'applied{name.title()}Cameras']=bool(headers) and all(r.get(f'{name}CoordinateCameras')==job[f'{name}CoordinateProgram']['cameras'] for r in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    result['outputFiles']=analyze_files(result.get('finishedOutputs',[]))
    result['warpFiles']=analyze_warp_files(rows);result['complete'] &= len(result['warpFiles'])==2 and all(r['verified'] for r in result['warpFiles'])
    result['complete'] &= len(result['outputFiles'])==2 and all(row['verified'] for row in result['outputFiles'])
    write(BASE/'selected-eye-report.json',result);print('V267 selected-eye pipeline:',result['complete'])


def merge_deferred_files(rows):
    ends=[(i,run,r) for i,(run,r) in enumerate(rows) if r.get('event')=='frame_end' and r.get('colorFrame')]
    outputs=[(run,r) for run,r in rows if r.get('event')=='finished_frame_output']
    saves=[(i,run,r) for i,(run,r) in enumerate(rows) if r.get('event')=='finished_frame_files']
    if len(ends)!=4 or len(outputs)!=4 or len(saves)!=2:return False
    last_index,last_run,last=ends[-1]
    expected={(run,r['frame']) for run,r in outputs[-2:]}
    if {(run,r['frame']) for _,run,r in saves}!=expected:return False
    for index,run,r in saves:
        if run!=last_run or index<=last_index or r.get('afterCaptureFrame')!=last['frame']:return False
    for run,r in outputs:
        keep=(run,r['frame']) in expected
        if r.get('filesPending') is not keep or r.get('planes'):return False
        if keep:
            saved=next(s for _,owner,s in saves if owner==run and s['frame']==r['frame'])
            if any(saved.get(k)!=r.get(k) for k in ('eye','generation')):return False
            r['planes']=saved.get('planes',[])
    return True


def analyze_files(outputs):
    import numpy as np
    from PIL import Image
    results=[]
    for row in outputs:
        if not row.get('planes'):continue
        folder=BASE/'runtime'/row['run']/'finished-frames'
        proof=dict(frame=row['frame'],eye=row['eye'],verified=True,planes=[])
        images={}
        for plane in row['planes']:
            name=plane['plane'];file=folder/plane['file']
            valid=file.is_file() and file.stat().st_size==plane['bytes'] and sha(file)==plane['sha256']
            proof['verified'] &= valid
            if not valid:
                proof['planes'].append(dict(plane=name,verified=False));continue
            dtype='<f2' if name=='motion' else '<u4' if name=='depth' else 'u1'
            shape=(plane['height'],plane['width'],2 if name=='motion' else 4) if name!='depth' else (plane['height'],plane['width'])
            array=np.fromfile(file,dtype=dtype).reshape(shape)
            info=dict(plane=name,verified=True,sha256=plane['sha256'],bytes=plane['bytes'])
            if name=='motion':
                info.update(nonfinite=int(np.count_nonzero(~np.isfinite(array))),maximumAbsolute=float(np.nanmax(np.abs(array))))
                proof['verified'] &= info['nonfinite']==0
            elif name=='depth':
                z=array&0xffffff;info.update(minimum=int(z.min()),maximum=int(z.max()),nonClearPixels=int(np.count_nonzero(z!=0xffffff)))
                proof['verified'] &= info['nonClearPixels']>0
            else:
                preview=folder/f"{row['frame']}-eye{row['eye']}-{name}.png"
                Image.fromarray(array if name=='ui' else array[:,:,:3]).save(preview)
                info['preview']=str(preview);info['previewSHA256']=sha(preview)
                images[name]=array
            proof['planes'].append(info)
        if 'world' in images and 'composite' in images:
            proof['uiChangedPixels']=int(np.count_nonzero(np.any(images['world']!=images['composite'],axis=2)))
        results.append(proof)
    return results


def analyze_warp_files(rows):
    import numpy as np
    from PIL import Image
    reports=[]
    saves=[(run,r) for run,r in rows if r.get('event')=='finished_frame_warp_files']
    declared=[(run,r['frame']) for run,r in rows if r.get('event')=='finished_frame_warp']
    if len(saves)!=2 or {(run,r['frame']) for run,r in saves}!=set(declared[-2:]):return []
    endframes=[r['frame'] for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    warps={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_warp'}
    for run,row in rows:
        if row.get('event')!='finished_frame_warp_files':continue
        source=warps.get((run,row['frame']),{})
        valid=bool(endframes) and row.get('afterCaptureFrame')==endframes[-1] and row.get('targetEye')==source.get('targetEye') and row.get('generation')==source.get('generation')
        valid &= row['frame'] in endframes[-2:] and {p['plane'] for p in row.get('planes',[])}=={'world','depth'}
        report=dict(frame=row['frame'],targetEye=row['targetEye'],verified=bool(valid),planes=[])
        for plane in row.get('planes',[]):
            path=BASE/'runtime'/run/'warped-frames'/plane['file']
            ok=path.is_file() and path.stat().st_size==plane['bytes'] and sha(path)==plane['sha256']
            report['verified'] &= ok
            if not ok:continue
            values=np.fromfile(path,dtype='u1' if plane['plane']=='world' else '<f4')
            detail=dict(plane=plane['plane'],sha256=plane['sha256'])
            if plane['plane']=='world':
                values=values.reshape(plane['height'],plane['width'],4);detail['coveredPixels']=int(np.count_nonzero(values[:,:,3]));report['verified'] &= detail['coveredPixels']>0
                preview=path.with_suffix('.png');Image.fromarray(values[:,:,:3]).save(preview);detail['preview']=str(preview)
            else:
                detail['nonfinite']=int(np.count_nonzero(~np.isfinite(values)));report['verified'] &= detail['nonfinite']==0
            report['planes'].append(detail)
        reports.append(report)
    return reports


def restore():configure();capture.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('compile','prepare','tests','resume','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
