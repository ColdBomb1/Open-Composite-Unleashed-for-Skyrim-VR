"""V274: publish the two completed physical-eye images as one private pair."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_target_ui as suite
from verify_afw_compact_boundaries import ROOT, INPUT, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v274-finished-pair'
PRIOR=BASE.parent/'v273-ui-raster-origin'
_configure=suite.configure
_compile_ui=suite.compile_ui
_test_ui=suite.test_ui
_verify=suite.verify
read,write=suite.read,suite.write


def configure():
    suite.BASE=BASE;suite.PRIOR=PRIOR;suite.REGRESSION=BASE.parent/'v274-regression'
    suite.CHANGED |= {'AFWCompactSceneTrial.h','AFWCompactManifestTests.cpp','AFWFinishedFrameUI.h',
        'AFWFinishedUITests.cpp','AFWCompactPresentation.h','AFWCompactPresentationTests.cpp'}
    _configure();suite.owned.capture.VERSION=274;suite.owned.capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    assert read(PRIOR/'selected-eye-report.json')['complete']
    job=read(PRIOR/'scene-job.json')
    job.update(connectedColorPhase=3,finishedPairPublication=True,
        finishedPlayerPrograms=read(BASE/'shaders/programs.json'),finishedUIPrograms=read(BASE/'ui-shaders/programs.json'),
        candidateDefinition='V274 atomic private physical-eye pair: sealed real-eye composite plus current reconstructed world/player/UI, original renderer grid, no XR submission')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def compile_ui():
    _compile_ui()
    suite.private.invoke(['cmake','--build',INPUT/'build/vs','--config','Release','--target',
        'OCUAFWCompactPresentationTests','--parallel','4'],BASE/'pair-build.txt')


def test_ui():
    _test_ui()
    commands=[];binary=INPUT/'build/vs/Release/OCUAFWCompactPresentationTests.exe'
    for device in ('hardware','warp'):
        path=BASE/f'pair-presentation-{device}.txt';suite.private.invoke([binary,device],path)
        assert 'postShaderInvocations=0' in path.read_text() and 'noD3DWarnings=1' in path.read_text()
        commands.append(dict(binary=binary.name,binarySHA256=sha(binary),output=str(path),sha256=sha(path)))
    with (BASE/'pair-collector-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_finished_pair.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'pair-tests.json',dict(passed=True,commands=commands))


def verify():
    configure()
    assert read(BASE/'scene-job.json')['connectedColorPhase']==3
    for device in ('hardware','warp'):
        result=read(BASE/f'ui-{device}/result.json')
        assert result['publishedPairBytesExact'] and result['publicationInvalidationTested'] and result['publicationShaderInvocations']==0
        assert read(suite.REGRESSION/f'manifest-{device}.json')['finishedPairPolicyTested']
    proof=read(BASE/'pair-tests.json');assert proof['passed']
    for command in proof['commands']:
        assert sha(INPUT/'build/vs/Release'/command['binary'])==command['binarySHA256']
        assert sha(Path(command['output']))==command['sha256']
    assert '\nOK\n' in (BASE/'pair-collector-tests.txt').read_text()
    _verify(extra_allowed={'connectedColorPhase','finishedPairPublication'},
        extra_sources=[Path(__file__),Path(__file__).with_name('test_afw_finished_pair.py'),
            INPUT/'src/AFWFinishedFramePair.h',INPUT/'tests/AFWCompactPresentationTests.cpp',
            ROOT/'OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWCompactPresentation.h'],
        extra_assets=[BASE/'pair-tests.json',BASE/'pair-collector-tests.txt']+[Path(c['output']) for c in proof['commands']])


def pair_evidence(rows):
    sources={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_output'}
    source_files={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_files'}
    ui={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_ui'}
    ui_files={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_ui_files'}
    saved={(run,r['frame']):r for run,r in rows if r.get('event')=='finished_frame_pair_files'}
    events=[(run,r) for run,r in rows if r.get('event')=='finished_frame_pair']
    good=len(events)==4 and len(saved)==2;reports=[]
    for index,(run,event) in enumerate(events):
        key=(run,event['frame']);source=sources.get(key,{});target=ui.get(key,{})
        valid=event.get('ready') is True and event.get('readyEyeMask')==3
        valid &= event.get('sourceEye')==index%2 and event.get('targetEye')==1-index%2
        valid &= source.get('eye')==event.get('sourceEye') and target.get('sourceEye')==event.get('sourceEye')
        valid &= event.get('sourceBoundary')=='sealed_post_ui' and event.get('targetBoundary')=='world_player_then_current_ui'
        valid &= event.get('reference')=='observed_renderer_grid_and_projection'
        valid &= event.get('nativeTargetInputs')==event.get('postPublicationShaderCalls')==0
        valid &= all(event.get(k) is False for k in ('xrAcquired','xrReleased','displayed','performanceMeasured'))
        valid &= all(event.get(k)==source.get(k)==target.get(k) for k in ('frame','generation','width','height'))
        valid &= event.get('filesPending')==(index>=2)
        stats=[]
        if index>=2:
            files=saved.get(key,{});planes=files.get('planes',[])
            valid &= files.get('afterCaptureFrame')==events[-1][1]['frame'] and [p.get('eye') for p in planes]==[0,1]
            valid &= all(files.get(k)==event.get(k) for k in ('frame','generation','sourceEye','targetEye','width','height'))
            for plane in planes:
                path=BASE/'runtime'/run/'pair-frames'/plane['file'];eye=plane['eye']
                sourceEye=event['sourceEye'];reference=source_files.get(key,{}) if eye==sourceEye else ui_files.get(key,{})
                label='composite' if eye==sourceEye else 'final'
                original=next((p for p in reference.get('planes',[]) if p.get('plane')==label),{})
                originalPath=BASE/'runtime'/run/('finished-frames' if eye==sourceEye else 'ui-frames')/original.get('file','missing')
                match=path.is_file() and originalPath.is_file() and bool(original)
                match &= plane.get('format')==28 and (plane.get('width'),plane.get('height'))==(event['width'],event['height'])
                if match:match=path.stat().st_size==event['width']*event['height']*4 and sha(path)==plane.get('sha256')==original.get('sha256')==sha(originalPath)
                valid &= match;stats.append(dict(eye=eye,role='real' if eye==sourceEye else 'reconstructed',exact=bool(match)))
        reports.append(dict(frame=event['frame'],verified=bool(valid),eyes=stats));good &= valid
    return dict(complete=bool(good),frames=reports)


def collect():
    configure();suite.collect()
    rows=[(p.parent.name,json.loads(line)) for p in (BASE/'runtime').glob('*/compact-scene.jsonl') for line in p.open()]
    result=read(BASE/'selected-eye-report.json');result['finishedPair']=pair_evidence(rows)
    result['complete'] &= result['finishedPair']['complete']
    write(BASE/'selected-eye-report.json',result);print('V274 finished pair:',result['complete'])


suite.configure=configure;suite.prepare=prepare;suite.compile_ui=compile_ui;suite.test_ui=test_ui

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('tests','resume','verify','deploy','collect','restore'))
    action=p.parse_args().action
    if action in ('verify','collect'):globals()[action]()
    else:getattr(suite,action)()
