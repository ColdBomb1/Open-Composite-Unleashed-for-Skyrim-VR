"""V262: source-qualified native Effect pixel identities for the right-eye pipeline."""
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

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v262-native-effects'
PRIOR=BASE.parent/'v261-selected-right'
GEOMETRY=BASE.parent/'v255-selected-eye'
read=history.read
write=history.write
CHANGED={'AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp','AFWSelectedGeometryReplay.cpp'}


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=262;capture.verify=verify


EFFECT='fc04414c31baae95d01f15f1ec9dec5440831f06c635edcfe2cf8f2cf6e4193c'
CATALOG=BASE.parent/'v132-native-catalog/20261002-175833-526307/all-replay-job.json'
NATIVE=Path(read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource'])


def effect_requests():
    catalog=read(CATALOG)
    target=next(r for r in catalog['requests'] if r['nativeSHA256']==EFFECT)
    allowed={m['name'] for m in target['recipe']['macros']}
    covered={p['original']['sha256'] for p in read(PRIOR/'scene-job.json')['programs']}
    records={r['nativeSHA256']:r for r in catalog['requests'] if r['recipe']['path']=='Effect.hlsl'
        and r['recipe']['profile']=='ps_5_0' and {m['name'] for m in r['recipe']['macros']}<=allowed}
    return [dict(records[h]) for h in sorted(records.keys()-covered)]


def compile():
    BASE.mkdir(exist_ok=True)
    job=read(CATALOG);requests=effect_requests();assert len(requests)==13 and EFFECT in {r['nativeSHA256'] for r in requests}
    known=read(PRIOR/'known-programs.json')['bytecodeFiles']
    for r in requests:
        r['nativeBytecodeFile']=known[r['nativeSHA256']]
        assert sha(Path(r['nativeBytecodeFile']))==r['nativeSHA256']
    job.update(requests=requests,depthOnly=True,bytecodeOutput=str(BASE/'depth-bytecode'))
    for name,digest in job['sources'].items():assert sha(NATIVE/name)==digest
    write(BASE/'effect-compiler-job.json',job);write(BASE/'effect-overlay.json',dict(overlayFiles=[]))
    exe=INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'
    with (BASE/'effect-compiler.txt').open('w') as log:
        subprocess.run([str(exe),str(NATIVE),str(BASE),str(BASE/'effect-compiler-job.json'),str(BASE/'effect-overlay.json'),str(BASE/'effect-results.jsonl')],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'effect-compiler-proof.json',dict(compilerSHA256=sha(exe),jobSHA256=sha(BASE/'effect-compiler-job.json'),resultsSHA256=sha(BASE/'effect-results.jsonl')))


def material_programs():
    proof=read(BASE/'effect-compiler-proof.json')
    assert proof['compilerSHA256']==sha(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe')
    assert proof['jobSHA256']==sha(BASE/'effect-compiler-job.json') and proof['resultsSHA256']==sha(BASE/'effect-results.jsonl')
    job=read(BASE/'effect-compiler-job.json');requests={r['ordinal']:r for r in job['requests']}
    for name,digest in job['sources'].items():assert sha(NATIVE/name)==digest
    programs=[];rows=[json.loads(line) for line in (BASE/'effect-results.jsonl').read_text().splitlines()]
    assert len(rows)==13 and {r['ordinal'] for r in rows}==set(requests)
    for row in rows:
        r=requests[row['ordinal']];assert row['native']['matched'] and row['native']['reproducedSHA256']==r['nativeSHA256']
        assert row['recipe']==r['recipe'] and len(row['variants'])==1
        v=row['variants'][0];assert v['compiled'] and v['depthOnlyCompatible'] and sha(Path(v['bytecodeFile']))==v['sha256']
        original=dict(path=r['nativeBytecodeFile'],sha256=r['nativeSHA256'])
        programs.append(dict(original=original,cameras=[dict(original),dict(original)],stage=1,
            recipe=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest(),
            depthOnly=dict(path=v['bytecodeFile'],sha256=v['sha256'])))
    assert {p['original']['sha256'] for p in programs}=={r['nativeSHA256'] for r in effect_requests()}
    return programs


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'selected-eye-report.json')['complete'] is False
    job=read(PRIOR/'scene-job.json');job['nativeMaterialPrograms']=material_programs()
    # Same exact native source tree as the original shader reproductions.
    payload=b''
    for name,digest in sorted(read(BASE/'effect-compiler-job.json')['sources'].items()):
        name_bytes=name.encode();payload+=struct.pack('<I',len(name_bytes))+name_bytes+bytes.fromhex(digest)
    job['nativeMaterialSourceTree']=hashlib.sha256(payload).hexdigest()
    job['candidateDefinition']='V262 fixed right-eye pipeline with 13 source-reproduced native Effect pixel identities and depth-only slices; other producers and shaders unchanged'
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def tests():
    prepare();folder=BASE.parent/'v262-regression';folder.mkdir(exist_ok=True)
    def prep_regression():
        job=read(BASE/'scene-job.json');write(folder/'scene-job.json',job)
        for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,folder/name)
        return job
    shader_prior=BASE.parent/'v253-burley-coordinates'
    shutil.copytree(shader_prior/'lighting-overlay',folder/'lighting-overlay',dirs_exist_ok=True)
    regression.BASE=folder;regression.prepare=prep_regression;regression.tests()
    finish_tests()


def resume():
    prepare();folder=BASE.parent/'v262-regression'
    ids=read(folder/'tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    assert len(read(folder/'test-commands.json'))==46
    finish_tests()


def finish_tests():
    with (BASE/'boundary-build.txt').open('w') as log:
        subprocess.run(['cmake','--build',str(INPUT/'build/vs'),'--config','Release','--target','OCUAFWQuerySwapTests','OCUAFWSelectedGeometryReplay','OCUAFWNativeMirrorTests','OCUAFWQueryBoundaryProbe','--parallel','4'],check=True,stdout=log,stderr=subprocess.STDOUT)
    boundaries=[]
    import time
    for device in ('hardware','warp'):
        for exe,label,args in (
            ('OCUAFWQuerySwapTests.exe','query-swap',[]),
            ('OCUAFWSelectedGeometryReplay.exe','geometry-state',[GEOMETRY/'geometry-failure-fixture.json']),
            ('OCUAFWSelectedGeometryReplay.exe','effect-state',[BASE/'effect-failure-fixture.json']),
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
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_native_effect_library.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'selected-tests.json',dict(passed=True,commands=commands))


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


def query_coverage(rows):
    starts={};ends={}
    for run,row in rows:
        key=(run,row.get('frame'))
        if row.get('phase')!=3:continue
        if row.get('event')=='query_checkpoint' and row.get('boundary')=='frame_begin':starts[key]=row.get('state',{})
        if row.get('event')=='frame_end' and row.get('colorFrame'):ends[key]=row.get('queryState',{})
    states=list(starts.values())+list(ends.values())
    known=lambda s:s.get('tracked') and s.get('entriesKnown') and not s.get('uncertain',True) and not s.get('failed',True) and s.get('entryPreparations')==1+s.get('stateSwaps',0)+s.get('protectionChanges',0)
    lists=max((s.get('commandLists',0) for s in states),default=0)
    return dict(queryCoverage=bool(starts) and starts.keys()==ends.keys() and all(known(s) for s in states) and lists>0,
                entryPreparations=max((s.get('entryPreparations',0) for s in states),default=0),commandLists=lists,contextStateSwaps=max((s.get('stateSwaps',0) for s in states),default=0))


def analyze(rows,execution_complete,eye_mask=2):
    rows=list(rows);result=history.analyze(rows,execution_complete,eye_mask)
    headers=[r for _,r in rows if r.get('event')=='header']
    result['activeEyeMask']=eye_mask
    result['explicitOwnership']=bool(headers) and all(r.get('activeEyeMask')==eye_mask for r in headers)
    result['nativeMaterialLibraryApplied']=bool(headers) and all(r.get('nativeMaterialPrograms')==13 for r in headers)
    active={e for e in (0,1) if eye_mask & (1<<e)}
    ends={(run,r['frame']) for run,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')}
    witnesses=[]
    for key in sorted(ends):
        frame=[r for run,r in rows if (run,r.get('frame'))==key]
        reports=[r.get('report',{}) for r in frame if r.get('event') in ('depth_stream_end','native_coordinate_depth_end','native_screen_shadows_end')]
        valid=len(reports)==3 and all(r.get('activeEyeMask')==eye_mask for r in reports)
        # Producer row counts must also exclude the inactive eye.
        for r in frame:
            if r.get('event') in history.world.REQUIRED:
                producer=r.get('producer',{})
                valid &= producer.get('enabled') is True and producer.get('report',{}).get('activeEyeMask')==eye_mask
                for stage in producer.get('stages',[]):
                    valid &= stage.get('cameraDraws',0)==len(active)*stage.get('draws',0)
                    valid &= stage.get('cameraDispatches',0)==len(active)*stage.get('dispatches',0)
        witnesses.append(dict(frame=key[1],valid=bool(valid)))
    result['ownershipWitnesses']=witnesses
    result['complete'] &= bool(result['explicitOwnership'] and result['nativeMaterialLibraryApplied'] and len(witnesses)==4 and all(w['valid'] for w in witnesses))
    return result


def verify():
    job=prepare();old=read(PRIOR/'verification.json');prior=read(PRIOR/'scene-job.json')
    allowed={'candidateDefinition','nativeMaterialPrograms','nativeMaterialSourceTree'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in prior.items() if k not in allowed}
    assert job['executionEyeMask']==2 and (job['width'],job['height'])==(7294,3647)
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
    folder=BASE.parent/'v262-regression';ids=read(folder/'tested-binaries.json')
    assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in ids}
    assert len(read(folder/'test-commands.json'))==46
    boundary=read(BASE/'boundary-tests.json');assert boundary['passed'] and len(boundary['commands'])==14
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
        assert manifest['nativeMaterialBankTested'] and manifest['createdNativeMaterialShaders']==26
        assert read(BASE/f'effect-state-{device}.json')['nativeMaterialIdentityTested']
        scene=read(folder/f'scene-{device}.json');assert scene['selectedDepthCopyTested'] and scene['selectedUIClearTested']
        water=read(folder/f'water-inputs-{device}.json');assert water['passed'] and len(water['selectedEyes'])==4
        for row in water['selectedEyes']:
            report=row['report'];eye=row['eye']
            assert report['activeEyeMask']==1<<eye and not report['failed'] and report['readyMaterialDraws']==2
            assert report['snapshotImagesPerEye'][eye]==1 and report['snapshotImagesPerEye'][1-eye]==0
    live=[PRIOR/'selected-eye-report.json',GEOMETRY/'geometry-failure-fixture.json',BASE/'effect-failure-fixture.json',BASE/'diagnosis.json',BASE/'effect-compiler-job.json',BASE/'effect-compiler-proof.json',BASE/'effect-results.jsonl',BASE/'effect-overlay.json']+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    fixture=read(BASE/'effect-failure-fixture.json')
    live += [Path(b['capturePath']) for stage in ('vs','ps') for b in fixture['state'][stage]['bindings'] if 'capturePath' in b]
    sources += [Path(__file__).with_name('test_afw_native_effect_library.py'),Path(__file__).with_name('test_afw_selected_water.py'),Path(__file__).with_name('test_afw_selected_depth_copy.py'),INPUT/'tests/AFWQueryBoundaryProbe.cpp',INPUT/'src/AFWContextCommandListObserver.h',INPUT/'CMakeLists.txt',INPUT/'tests/AFWSelectedGeometryReplay.cpp',INPUT/'tests/AFWQuerySwapTests.cpp',Path(__file__)]
    snapshot=BASE/'source-snapshots';snapshot.mkdir(exist_ok=True);snapshots=[]
    for p in sorted(set(sources)):
        dst=snapshot/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assert all('OK' in (BASE/name).read_text() for name in ('depth-collector-tests.txt','water-collector-tests.txt','effect-collector-tests.txt'))
    local=[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','selected-tests.json','collector-tests.txt','depth-collector-tests.txt','water-collector-tests.txt','effect-collector-tests.txt')]
    local+=list(folder.glob('*.json'))+[Path(c['output']) for c in proof['commands']]+[BASE/'boundary-tests.json']+[Path(c['output']) for c in boundary['commands']]
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=snapshots,
        assets=[dict(path=str(p),sha256=sha(p)) for p in local+live+[Path(p['depthOnly']['path']) for p in job['nativeMaterialPrograms']]+[Path(p['original']['path']) for p in job['nativeMaterialPrograms']]],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V262 verified: native Effect shader library, selected-eye water, UI and depth copies, full regression passed.')


def deploy():
    configure();assert not MARKER.exists();capture.deploy()
    path=BASE/'deployment.json';receipt=read(path);receipt['created'].append(str(MARKER))
    receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',connectedFrame=False,performanceMeasured=False)
    write(path,receipt);shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json');print('V262 right-eye native Effect test armed; Skyrim was not launched.')


def collect():
    configure();capture.collect();execution=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    result=analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']),2)
    headers=[r for _,r in rows if r.get('event')=='header'];job=read(BASE/'scene-job.json')
    for name in ('burley','deferred'):
        result[f'applied{name.title()}Cameras']=bool(headers) and all(r.get(f'{name}CoordinateCameras')==job[f'{name}CoordinateProgram']['cameras'] for r in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    result.update(query_coverage(rows))
    result.update(depth_copy_ownership(rows,job['executionEyeMask']))
    result['complete'] &= result['depthCopyOwnership']
    result.update(water_input_ownership(rows,job['executionEyeMask']))
    result['complete'] &= result['waterInputOwnership']
    result['complete'] &= result['queryCoverage']
    write(BASE/'selected-eye-report.json',result);print('V262 selected-eye pipeline:',result['complete'])


def restore():configure();capture.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('compile','prepare','tests','resume','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
