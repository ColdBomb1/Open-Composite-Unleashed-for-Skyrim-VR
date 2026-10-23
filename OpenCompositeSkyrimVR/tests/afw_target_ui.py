"""V271: reconstruct retained player surfaces separately from the private world warp."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_owned_warp as owned
import afw_private_player as private
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v271-target-ui'
PRIOR = BASE.parent / 'v270-private-player'
REGRESSION = BASE.parent / 'v271-regression'
read, write = owned.read, owned.write
_configure = owned.configure
CHANGED = {'CMakeLists.txt', 'AFWCompactSceneTrial.h', 'AFWCompactManifestTests.cpp', 'AFWFinishedFramePlayer.h'}


def configure():
    private.BASE = BASE
    owned.BASE = BASE
    _configure()
    owned.capture.VERSION = 271
    owned.capture.verify = verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR / 'selected-eye-report.json')['complete']
    job = read(PRIOR / 'scene-job.json')
    job.update(finishedTargetUI=True, finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        finishedPlayerGeometry=True, finishedPlayerReconstruction=True, finishedPlayerPrograms=read(BASE/'shaders/programs.json'),
        candidateDefinition='V271 target-eye UI replay against generated depth after private world/player warp; no game world postprocessing after warp')
    write(BASE / 'scene-job.json', job)
    for name in ('known-programs.json', 'capture.request'):
        shutil.copyfile(PRIOR / name, BASE / name)
    return job


def tests():
    configure(); compile_ui()
    private.main()
    shutil.copyfile(BASE/'saved-inputs.json', BASE/'private-player-inputs.json')
    configure(); prepare()
    for source, target in ((PRIOR / 'saved-inputs.json', 'saved-inputs.json'),
                           (BASE.parent / 'v267-owned-warp/small-inputs.json', 'small-inputs.json')):
        fixture = read(source)
        fixture['programs'] = read(PRIOR / 'scene-job.json')['finishedWarpPrograms']
        write(BASE / target, fixture)
    shutil.copyfile(BASE.parent / 'v267-owned-warp/utility-failure-fixture.json', BASE / 'utility-failure-fixture.json')
    REGRESSION.mkdir(exist_ok=True)
    def prep_regression():
        job = prepare(); write(REGRESSION / 'scene-job.json', job)
        for name in ('known-programs.json', 'capture.request'):
            shutil.copyfile(BASE / name, REGRESSION / name)
        return job
    shutil.copytree(BASE.parent / 'v253-burley-coordinates/lighting-overlay', REGRESSION / 'lighting-overlay', dirs_exist_ok=True)
    owned.regression.BASE = REGRESSION
    owned.regression.prepare = prep_regression
    owned.regression.tests()
    finish_tests()


def finish_tests():
    configure()
    owned.finish_tests()
    with (BASE / 'geometry-build.txt').open('w') as log:
        subprocess.run(['cmake', '--build', str(INPUT / 'build/vs'), '--config', 'Release', '--target',
            'OCUAFWFinishedGeometryTests', 'OCUAFWGeometryStreamTests', '--parallel', '4'], check=True, stdout=log, stderr=subprocess.STDOUT)
    results=[]
    for device in ('hardware', 'warp'):
        for exe, args, label in (
            ('OCUAFWFinishedGeometryTests.exe', [BASE / f'geometry-{device}'], 'geometry'),
            ('OCUAFWGeometryStreamTests.exe', [], 'stream')):
            output = BASE / f'{label}-{device}.txt'
            with output.open('w') as log:
                subprocess.run([str(INPUT / 'build/vs/Release' / exe), device, *map(str,args)], check=True, stdout=log, stderr=subprocess.STDOUT)
            results.append(dict(binary=exe, binarySHA256=sha(INPUT / 'build/vs/Release' / exe), output=str(output), sha256=sha(output)))
        proof = read(BASE / f'geometry-{device}/result.json')
        assert all(proof[k] for k in ('passed', 'deferredSnapshots', 'renderedColorUnchanged', 'liveAncestry')) and proof['debugWarnings']==0
    write(BASE / 'geometry-tests.json', dict(passed=True, commands=results))
    with (BASE/'geometry-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_retained_player.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    with (BASE/'player-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
                        '-p','test_afw_player_reconstruction.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    private.software()
    test_ui()


def resume():
    ids=read(REGRESSION/'tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    assert len(read(REGRESSION/'test-commands.json'))==46
    finish_tests()


def verify(extra_allowed=(),extra_sources=(),extra_assets=()):
    configure(); job=prepare()
    previous=read(PRIOR / 'scene-job.json');allowed={'candidateDefinition','finishedPlayerGeometry','finishedPlayerReconstruction','finishedPlayerPrograms','finishedTargetUI','finishedUIPrograms'} | set(extra_allowed)
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in previous.items() if k not in allowed}
    assert (job['width'],job['height'])==(7294,3647) and job['finishedPlayerGeometry'] is True and job['finishedPlayerReconstruction'] is True
    old=read(PRIOR / 'verification.json')
    receipt=read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else {}
    if receipt.get('status')=='deployed':
        for item in receipt['originals']:
            assert sha(Path(item['backup']))==item['sha256']
            assert sha(Path(item['path']))==(receipt['candidateInputSHA256'] if Path(item['path']).suffix=='.dll' else receipt['testIniSHA256'])
        assert sha(owned.MARKER)==sha(BASE/'scene-job.json')
    else: baseline()
    installed_sources();assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==owned.capture.ORIGINAL_CS
    sources=[]
    for item in old['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        source=Path(item['path'])
        if source.name not in CHANGED: assert sha(source)==item['sha256'],str(source)
        sources.append(source)
    assets={a['path']:a for a in old['assets']+old['reusedAssets']}
    for item in assets.values(): assert sha(Path(item['path']))==item['sha256'],item['path']
    ids=read(REGRESSION/'tested-binaries.json')
    assert ids=={name:sha(INPUT/'build/vs/Release'/name) for name in ids}
    core=read(REGRESSION/'test-commands.json');assert len(core)==46
    for command in core:
        result=read(REGRESSION/f"{command['label']}-{command['device']}.json")
        assert result.get('passed',True) and result.get('debugWarnings',0)==0
    local=[REGRESSION/'tested-binaries.json', REGRESSION/'test-commands.json']
    for manifest in ('boundary-tests.json','warp-tests.json','selected-tests.json','geometry-tests.json'):
        report=read(BASE/manifest);assert report['passed']
        records=report.get('commands',report.get('reports',[]));assert records
        for command in records:
            assert sha(Path(command['output']))==command['sha256']
            if 'binarySHA256' in command:assert sha(INPUT/'build/vs/Release'/command['binary'])==command['binarySHA256']
            local.append(Path(command['output']))
        local.append(BASE/manifest)
    for device in ('hardware','warp'):
        assert read(REGRESSION/f'manifest-{device}.json')['finishedPlayerPolicyTested']
        proof=read(BASE/f'geometry-{device}/result.json')
        assert proof['passed'] and proof['debugWarnings']==0 and proof['renderedColorUnchanged'] and proof['deferredSnapshots']
        local.append(BASE/f'geometry-{device}/result.json')
    assert '\nOK\n' in (BASE/'geometry-collector-tests.txt').read_text()
    local.append(BASE/'geometry-collector-tests.txt')
    assert '\nOK\n' in (BASE/'player-collector-tests.txt').read_text()
    local.append(BASE/'player-collector-tests.txt')
    player=read(BASE/'hardware/result.json'); assert player['passed'] and player['debugWarnings']==0
    assert len(player['results'])==2 and all(r['sameEyeMismatched']==0 and r['targetCovered']>0 for r in player['results'])
    local += [BASE/'hardware/result.json', BASE/'private-player-inputs.json'] + list((BASE/'shaders').glob('*'))
    for device in ('hardware','software'):
        assert read(BASE/device/'validation.json')['passed']
        result=read(BASE/device/'result.json');assert result['passed'] and result['debugWarnings']==0
        local += [BASE/device/'validation.json',BASE/device/'result.json']
    assert all(read(REGRESSION/f'manifest-{device}.json')['finishedReconstructionPolicyTested'] for device in ('hardware','warp'))
    local.append(BASE/'small-private-inputs.json')
    sources.append(Path(__file__).with_name('test_afw_player_reconstruction.py'))
    proof=read(BASE/'shader-proof.json')
    assert proof['binarySHA256']==sha(INPUT/'build/vs/Release/OCUAFWFinishedPlayerTests.exe')
    expected_programs=job['finishedPlayerPrograms']+([job['finishedBackgroundProgram']] if 'finishedBackgroundProgram' in job else [])
    assert proof['programs']==expected_programs
    assert all(sha(private.SHADERS/name)==digest for name,digest in proof['sources'].items())
    sources += [private.SHADERS/name for name in proof['sources']]
    local.append(BASE/'shader-proof.json')
    local+=list(REGRESSION.glob('*.json'))+[BASE/'scene-job.json',BASE/'known-programs.json',BASE/'capture.request']
    sources += [Path(__file__), Path(private.__file__), INPUT/'src/AFWFinishedFramePlayer.h', ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerMask.h', ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayer.h', ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWFinishedEyePlayerFrame.h', INPUT/'tests/AFWFinishedPlayerTests.cpp', private.SHADERS/'player-geometry-mask.hlsl', Path(__file__).with_name('test_afw_retained_player.py'), INPUT/'src/AFWFinishedFrameGeometry.h', INPUT/'src/AFWGeometryStream.h', INPUT/'tests/AFWGeometryStreamTests.cpp', INPUT/'tests/AFWFinishedGeometryTests.cpp', INPUT/'tests/AFWCompactManifestTests.cpp']
    verify_ui(local, sources, job)
    sources += list(extra_sources);local += list(extra_assets)
    snapshot=BASE/'source-snapshots';snapshot.mkdir(exist_ok=True);files=[]
    for source in sorted(set(sources)):
        copy=snapshot/source.name;shutil.copyfile(source,copy);files.append(dict(path=str(source),snapshot=str(copy),sha256=sha(source)))
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=files,
        assets=[dict(path=str(p),sha256=sha(p)) for p in set(local)],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print(f'V{owned.capture.VERSION} verified: private finished-eye pipeline, original rendering preserved, complete rendering regression.')


def geometry_evidence(rows,require_player=True):
    import numpy as np
    frames=[r for _,r in rows if r.get('event')=='finished_player_geometry']
    files=[(run,r) for run,r in rows if r.get('event')=='finished_player_geometry_files']
    ends=[r for _,r in rows if r.get('event')=='frame_end' and r.get('colorFrame')]
    sources={r['frame']:r for _,r in rows if r.get('event')=='finished_frame_output'}
    complete=len(frames)==4 and len(files)==2 and len(ends)==4
    reports=[]
    for index,row in enumerate(frames):
        valid=row.get('source')=='selected_private_material_draw' and row.get('nativePartnerInputs')==row.get('additionalMaterialDraws')==0
        valid &= row.get('stride')==32 and row.get('eye')==index%2 and row.get('frame')==ends[index]['frame'] if index<len(ends) else False
        source=sources.get(row.get('frame'),{})
        valid &= bool(source) and all(row.get(k)==source.get(k) for k in ('eye','generation','width','height'))
        valid &= row.get('filesPending')==(index>=2)
        draws=row.get('draws',[]);count=0
        for draw in draws:
            valid &= draw.get('eye')==row['eye'] and draw.get('first')==count and draw.get('count',0)>0 and draw['count']%3==0
            count+=draw.get('count',0)
        valid &= count==row.get('vertices') and (count>0 or not require_player)
        if row.get('filesPending'):
            matching=[(run,r) for run,r in files if r.get('frame')==row['frame']]
            valid &= len(matching)==1
            if matching:
                run,saved=matching[0];path=BASE/'runtime'/run/'player-geometry'/saved['file']
                valid &= saved.get('eye')==row['eye'] and saved.get('generation')==row.get('generation') and bool(ends) and saved.get('afterCaptureFrame')==ends[-1]['frame']
                valid &= path.is_file() and path.stat().st_size==count*32 and sha(path)==saved.get('sha256')
                if path.is_file() and path.stat().st_size==count*32:
                    values=np.fromfile(path,dtype='<f4').reshape(-1,8)
                    valid &= bool(np.all(np.isfinite(values)))
        reports.append(dict(frame=row['frame'],eye=row['eye'],draws=len(draws),vertices=count,verified=bool(valid)))
        complete &= valid
    return dict(complete=bool(complete),frames=reports)


def player_evidence(rows,require_player=True):
    import numpy as np
    events=[r for _,r in rows if r.get('event')=='finished_frame_player']
    saved=[(run,r) for run,r in rows if r.get('event')=='finished_frame_player_files']
    sources={r['frame']:r for _,r in rows if r.get('event')=='finished_frame_output'}
    warps={r['frame']:r for _,r in rows if r.get('event')=='finished_frame_warp'}
    headers=[r for _,r in rows if r.get('event')=='header']
    good=len(events)==4 and len(saved)==2 and bool(headers) and all(h.get('finishedPlayerReconstruction') is True for h in headers)
    reports=[]
    for index,event in enumerate(events):
        valid=event.get('ready') is True and event.get('worldPlayerSeparated') is True
        valid &= event.get('sourceEye')==index%2 and event.get('targetEye')==1-index%2 and event.get('historyUsed')==(index>0)
        valid &= event.get('nativeTargetInputs')==event.get('additionalMaterialDraws')==event.get('uiInputs')==0
        valid &= event.get('postProcessingAfterWarp') is False and event.get('displayed') is False and event.get('filesPending')==(index>=2)
        source=sources.get(event.get('frame'),{}); warp=warps.get(event.get('frame'),{})
        valid &= bool(source) and all(event.get(k)==source.get(k) for k in ('frame','generation','width','height'))
        valid &= source.get('eye')==event.get('sourceEye') and warp.get('sourceEye')==event.get('sourceEye') and warp.get('targetEye')==event.get('targetEye')
        valid &= warp.get('playerMode')=='retained_player_separated' and (event.get('draws',0)>0 or not require_player)
        stats={}
        if index>=2:
            matches=[(run,r) for run,r in saved if r.get('frame')==event.get('frame')]
            valid &= len(matches)==1
            if matches:
                run,files=matches[0]
                valid &= all(files.get(k)==event.get(k) for k in ('generation','sourceEye','targetEye','width','height'))
                valid &= files.get('afterCaptureFrame')==events[-1].get('frame')
                planes=files.get('planes',[])
                valid &= [p.get('plane') for p in planes]==['source-mask','player','combined','depth']
                for p in planes:
                    path=BASE/'runtime'/run/'player-frames'/p['file'];bpp=1 if p['plane']=='source-mask' else 4
                    valid &= p.get('format')==({'source-mask':62,'depth':41}.get(p['plane'],28))
                    valid &= p.get('width')==event['width'] and p.get('height')==event['height'] and path.is_file()
                    if not path.is_file():continue
                    valid &= path.stat().st_size==event['width']*event['height']*bpp and sha(path)==p.get('sha256')
                    if path.stat().st_size!=event['width']*event['height']*bpp:continue
                    a=np.fromfile(path,dtype='<f4' if p['plane']=='depth' else 'u1')
                    if p['plane']=='source-mask':
                        valid &= bool(np.all(a<=1)) and (bool(np.any(a)) if require_player or event.get('draws',0)>0 else not bool(np.any(a)));stats['maskPixels']=int(np.count_nonzero(a))
                    elif p['plane']=='depth':valid &= bool(np.all(np.isfinite(a))) and bool(np.all((a>=0)&(a<=1)))
                    else:
                        valid &= bool(np.any(a[3::4])) if p['plane']=='combined' or require_player or event.get('draws',0)>0 else not bool(np.any(a[3::4]));stats[p['plane']+'Pixels']=int(np.count_nonzero(a[3::4]))
        reports.append(dict(frame=event.get('frame'),verified=bool(valid),**stats));good &= valid
    return dict(complete=bool(good),frames=reports)


def collect(phase=3,require_player=True):
    configure();owned.capture.collect();execution=read(BASE/'execution-report.json')
    rows=[(path.parent.name,json.loads(line)) for path in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in path.open()]
    deferred=owned.merge_deferred_files(rows)
    result=owned.analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']),phase=phase)
    result['deferredFilesComplete']=deferred;result['complete'] &= deferred
    result['outputFiles']=owned.analyze_files(result.get('finishedOutputs',[]));result['warpFiles']=owned.analyze_warp_files(rows)
    for name in ('outputFiles','warpFiles'):result['complete'] &= len(result[name])==2 and all(r['verified'] for r in result[name])
    result['playerGeometry']=geometry_evidence(rows,require_player);result['complete'] &= result['playerGeometry']['complete']
    result['playerReconstruction']=player_evidence(rows,require_player);result['complete'] &= result['playerReconstruction']['complete']
    result['targetUI']=ui_evidence(rows);result['complete'] &= result['targetUI']['complete']
    write(BASE/'selected-eye-report.json',result);print(f'V{owned.capture.VERSION} finished-eye capture:',result['complete'])


def deploy():
    configure();assert not owned.MARKER.exists();owned.capture.deploy()
    receipt=read(BASE/'deployment.json');receipt['created'].append(str(owned.MARKER))
    receipt.update(offscreenCompactScene=True,connectedFrame=False,performanceMeasured=False)
    write(BASE/'deployment.json',receipt);shutil.copyfile(BASE/'scene-job.json',owned.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(owned.MARKER)==sha(BASE/'scene-job.json');print(f'V{owned.capture.VERSION} armed; Skyrim was not launched.')


def restore():configure();owned.capture.restore()



def compile_ui():
    BASE.mkdir(exist_ok=True)
    private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target','OCUAFWFinishedUITests','OCUAFWFinishedPlayerTests','--parallel','4'],BASE/'ui-build.txt')
    write(BASE/'ui-compile.json',dict(compileSource=str(private.SHADERS)))
    binary=INPUT/'build/vs/Release/OCUAFWFinishedUITests.exe'
    private.invoke([binary,'hardware',BASE/'ui-compile.json',BASE/'ui-shaders'],BASE/'ui-compile.txt')
    programs=read(BASE/'ui-shaders/programs.json')
    write(BASE/'test-job.json',dict(programs=programs))
    write(BASE/'ui-shader-proof.json',dict(binarySHA256=sha(binary),programs=programs,
        sources={name:sha(private.SHADERS/name) for name in ('ui-depth.hlsl','ui-compose.hlsl')}))


def test_ui():
    binary=INPUT/'build/vs/Release/OCUAFWFinishedUITests.exe'
    commands=[]
    for device in ('hardware','warp'):
        folder=BASE/f'ui-{device}'
        private.invoke([binary,device,BASE/'test-job.json',folder],BASE/f'ui-{device}.txt')
        output=folder/'result.json';report=read(output)
        assert all(report[k] for k in ('passed','retainedInputsImmutable','bothEyePixelsExact','scissorsExact','stateRestored'))
        assert report['debugWarnings']==0 and len(report['results'])==4
        commands.append(dict(binary=binary.name,binarySHA256=sha(binary),output=str(output),sha256=sha(output)))
    with (BASE/'ui-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),'-p','test_afw_target_ui.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'ui-tests.json',dict(passed=True,commands=commands))


def verify_ui(local,sources,job):
    assert job['finishedTargetUI'] is True
    proof=read(BASE/'ui-shader-proof.json')
    assert proof['binarySHA256']==sha(INPUT/'build/vs/Release/OCUAFWFinishedUITests.exe')
    assert proof['programs']==job['finishedUIPrograms']
    assert all(sha(private.SHADERS/name)==digest for name,digest in proof['sources'].items())
    report=read(BASE/'ui-tests.json');assert report['passed']
    for command in report['commands']:
        assert sha(Path(command['output']))==command['sha256']
        assert sha(INPUT/'build/vs/Release'/command['binary'])==command['binarySHA256']
        result=read(Path(command['output']))
        assert result['passed'] and result['debugWarnings']==0 and len(result['results'])==4
        local.append(Path(command['output']))
    assert all(read(REGRESSION/f'manifest-{device}.json')['finishedUIPolicyTested'] for device in ('hardware','warp'))
    assert '\nOK\n' in (BASE/'ui-collector-tests.txt').read_text()
    local += [BASE/'ui-shader-proof.json',BASE/'ui-tests.json',BASE/'ui-collector-tests.txt']+list((BASE/'ui-shaders').glob('*'))
    sources += [private.SHADERS/name for name in proof['sources']]
    sources += [INPUT/'src/AFWRetainedUIDraw.h',INPUT/'src/AFWFinishedFrameUI.h',INPUT/'tests/AFWFinishedUITests.cpp',Path(__file__).with_name('test_afw_target_ui.py')]


def ui_evidence(rows):
    import numpy as np
    sources={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_output'}
    source_files={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_files'}
    player_files={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_player_files'}
    events=[(run,r) for run,r in rows if r.get('event')=='finished_frame_ui']
    saved={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_ui_files'}
    headers=[r for _,r in rows if r.get('event')=='header']
    good=len(events)==4 and len(saved)==2 and bool(headers) and all(h.get('finishedTargetUI') is True for h in headers)
    reports=[]
    for index,(run,event) in enumerate(events):
        key=(run,event.get('frame'));source=sources.get(key,{})
        valid=event.get('ready') is True and event.get('currentTargetUI') is True
        valid &= event.get('sourceEye')==index%2 and event.get('targetEye')==1-index%2
        valid &= event.get('nativeTargetInputs')==0 and event.get('worldPostProcessingAfterWarp') is False
        valid &= event.get('displayed') is False and event.get('performanceMeasured') is False
        valid &= event.get('filesPending')==(index>=2)
        valid &= all(event.get(k)==source.get(k) for k in ('frame','generation','width','height')) and source.get('eye')==event.get('sourceEye')
        valid &= (event.get('draws',0)>0 or not require_player) and event.get('referenceRealEyeUIDraws')==event.get('draws') and 0<event.get('retainedInputBytes',0)<=320*1024*1024
        stats={}
        if index>=2:
            files=saved.get(key,{})
            valid &= bool(files) and all(files.get(k)==event.get(k) for k in ('generation','sourceEye','targetEye','width','height'))
            valid &= files.get('afterCaptureFrame')==events[-1][1]['frame']
            planes=files.get('planes',[]);valid &= [p.get('plane') for p in planes]==['source-control','target-ui','final']
            images={}
            for p in planes:
                path=BASE/'runtime'/run/'ui-frames'/p['file']
                valid &= p.get('format')==28 and (p.get('width'),p.get('height'))==(event['width'],event['height'])
                valid &= path.is_file() and path.stat().st_size==event['width']*event['height']*4 and sha(path)==p.get('sha256')
                if path.is_file() and path.stat().st_size==event['width']*event['height']*4:images[p['plane']]=np.fromfile(path,dtype='u1').reshape(-1,4)
            if len(images)==3:
                sp=source_files.get(key,{}).get('planes',[])
                pp=player_files.get(key,{}).get('planes',[])
                sf=next((p for p in sp if p.get('plane')=='ui'),{})
                pf=next((p for p in pp if p.get('plane')=='combined'),{})
                if not sf or not pf:valid=False
                else:
                    control=BASE/'runtime'/run/'finished-frames'/sf['file']
                    combined=BASE/'runtime'/run/'player-frames'/pf['file']
                    valid &= control.is_file() and sha(control)==sf['sha256'] and combined.is_file() and sha(combined)==pf['sha256']
                    if control.is_file() and combined.is_file():
                        stats['sourceControlMismatchedBytes']=int(np.count_nonzero(np.fromfile(control,dtype='u1').reshape(-1,4)!=images['source-control']))
                        stats['targetUIChangedPixels']=int(np.count_nonzero(np.any(images['target-ui'][:,:3]!=0,axis=1)))
                        expected=np.clip(images['target-ui'].astype('f4')+np.fromfile(combined,dtype='u1').reshape(-1,4)*images['target-ui'][:,3:4].astype('f4')/255,0,255)
                        stats['compositionMaxError']=float(np.max(np.abs(expected-images['final'].astype('f4'))))
                        stats['sourceUIChangedPixels']=int(np.count_nonzero(np.any(images['source-control'][:,:3]!=0,axis=1)))
                        valid &= stats['sourceControlMismatchedBytes']==0 and stats['compositionMaxError']<=1.01
                        valid &= stats['sourceUIChangedPixels']==0 or stats['targetUIChangedPixels']>0
        reports.append(dict(frame=event.get('frame'),verified=bool(valid),**stats));good &= valid
    return dict(complete=bool(good),frames=reports)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('prepare','tests','resume','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
