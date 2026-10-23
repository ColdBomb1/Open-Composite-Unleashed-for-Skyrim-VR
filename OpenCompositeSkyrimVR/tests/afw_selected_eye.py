"""V255: selected-eye geometry, postprocessing and history ownership."""
import argparse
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

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v255-selected-eye'
PRIOR=BASE.parent/'v254-history-sequence'
read=history.read
write=history.write
CHANGED=set("""AFWCompactAlphaHistory.h AFWCompactConnectedCompute.h AFWCompactCopyCompute.h AFWCompactDepthStream.h
AFWCompactExposureHistory.h AFWCompactReflections.h AFWCompactSceneInputs.h AFWCompactSceneTrial.h AFWCompactShaderBank.h
AFWCompactVolumetricBlur.h AFWCompactVolumetricHistory.h AFWCompactWaterHistory.h AFWCompactWaterInputs.h
AFWNativeCoordinateDepth.h AFWNativeCoordinateMaterials.h AFWNativeScreenAudit.h AFWNativeScreenPass.h
AFWNativeScreenShadows.h AFWNativeShadowMask.h AFWCompactHDRTests.cpp AFWCompactManifestTests.cpp
AFWCompactSceneTrialTests.cpp AFWCompactVolumetricTests.cpp afw_history_sequence.py afw_world_pipeline.py""".split())


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=255;capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'history-sequence-report.json')['complete']
    job=read(PRIOR/'scene-job.json')
    job.update(executionEyeMask=1,candidateDefinition='V255 fixed left-eye private execution for four WORLD frames; selected geometry, material, shadow, post and history ownership; native display remains the reference')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def tests():
    prepare();folder=BASE.parent/'v255-regression';folder.mkdir(exist_ok=True)
    def prep_regression():
        job=read(PRIOR/'scene-job.json');write(folder/'scene-job.json',job)
        for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,folder/name)
        return job
    shader_prior=BASE.parent/'v253-burley-coordinates'
    shutil.copytree(shader_prior/'lighting-overlay',folder/'lighting-overlay',dirs_exist_ok=True)
    regression.BASE=folder;regression.prepare=prep_regression;regression.tests()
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
    write(BASE/'selected-tests.json',dict(passed=True,commands=commands))


def analyze(rows,execution_complete,eye_mask=1):
    rows=list(rows);result=history.analyze(rows,execution_complete,eye_mask)
    headers=[r for _,r in rows if r.get('event')=='header']
    result['activeEyeMask']=eye_mask
    result['explicitOwnership']=bool(headers) and all(r.get('activeEyeMask')==eye_mask for r in headers)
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
    result['complete'] &= bool(result['explicitOwnership'] and len(witnesses)==4 and all(w['valid'] for w in witnesses))
    return result


def verify():
    job=prepare();old=read(PRIOR/'verification.json');prior=read(PRIOR/'scene-job.json')
    allowed={'executionEyeMask','candidateDefinition'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in prior.items() if k not in allowed}
    assert job['executionEyeMask']==1 and (job['width'],job['height'])==(7294,3647)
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
    folder=BASE.parent/'v255-regression';ids=read(folder/'tested-binaries.json')
    assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in ids}
    assert len(read(folder/'test-commands.json'))==46
    proof=read(BASE/'selected-tests.json');assert proof['passed'] and len(proof['commands'])==8
    for command in proof['commands']:
        result=read(Path(command['output']));assert sha(Path(command['output']))==command['sha256']
        assert result['passed'] and result['activeEyeMask']==command['eyeMask'] and result['debugWarnings']==0
    live=[PRIOR/'history-sequence-report.json']+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    sources += [INPUT/'src/AFWCompactWorkDomain.h',INPUT/'tests/AFWSelectedEyeTests.h',Path(__file__),Path(__file__).with_name('test_afw_selected_eye.py')]
    snapshot=BASE/'source-snapshots';snapshot.mkdir(exist_ok=True);snapshots=[]
    for p in sorted(set(sources)):
        dst=snapshot/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    local=[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','selected-tests.json','collector-tests.txt')]
    local+=list(folder.glob('*.json'))+[Path(c['output']) for c in proof['commands']]
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=snapshots,
        assets=[dict(path=str(p),sha256=sha(p)) for p in local+live],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V255 verified: both fixed-eye modes pass offline; full regression passed.')


def deploy():
    configure();assert not MARKER.exists();capture.deploy()
    path=BASE/'deployment.json';receipt=read(path);receipt['created'].append(str(MARKER))
    receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',connectedFrame=False,performanceMeasured=False)
    write(path,receipt);shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json');print('V255 selected-eye test armed; Skyrim was not launched.')


def collect():
    configure();capture.collect();execution=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    result=analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']))
    headers=[r for _,r in rows if r.get('event')=='header'];job=read(BASE/'scene-job.json')
    for name in ('burley','deferred'):
        result[f'applied{name.title()}Cameras']=bool(headers) and all(r.get(f'{name}CoordinateCameras')==job[f'{name}CoordinateProgram']['cameras'] for r in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    write(BASE/'selected-eye-report.json',result);print('V255 selected-eye pipeline:',result['complete'])


def restore():configure();capture.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
