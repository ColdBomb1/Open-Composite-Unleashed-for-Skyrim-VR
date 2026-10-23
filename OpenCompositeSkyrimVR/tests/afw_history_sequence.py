"""V254: four complete WORLD frames using private history and screen shadows."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

import afw_burley_native_coordinates as previous
import afw_native_execution as capture
import afw_world_pipeline as world
from afw_compact_mixed_depth import MARKER
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v254-history-sequence'
PRIOR=BASE.parent/'v253-burley-coordinates'
read=previous.read
write=world.write
CHANGED={'AFWCompactSceneTrial.h','AFWNativeExecutionCapture.h','AFWNativeExecutionTests.cpp','AFWCompactManifestTests.cpp'}
HISTORY_EVENTS=('volumetric_history_commit','alpha_history_commit','exposure_history_commit','water_history_commit')


def configure():
    capture.ARTIFACT=BASE;capture.VERSION=254;capture.verify=verify


def prepare():
    BASE.mkdir(exist_ok=True)
    result=read(PRIOR/'world-pipeline-report.json')
    assert result['complete'] and result['appliedBurleyCameras'] and result['appliedDeferredCameras']
    job=read(PRIOR/'scene-job.json')
    job.update(connectedColorFrameLimit=4,nativeScreenShadowMaterialControl=False,minimumRasterSamples=1000000,
        candidateDefinition='V254 four consecutive WORLD frames: private screen-shadow inputs throughout, three private temporal-history reuses, prior exact stage controls retained; per-draw image audits already qualified and not repeated')
    write(BASE/'scene-job.json',job)
    for name in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/name,BASE/name)
    return job


def tests():
    prepare()
    # Reuse the same regression commands with a new immutable job, not old
    # results. Its specialized shader regressions keep the qualified sources.
    shutil.copytree(PRIOR/'lighting-overlay',BASE/'lighting-overlay',dirs_exist_ok=True)
    previous.BASE=BASE;previous.prepare=prepare
    previous.tests()
    with (BASE/'sequence-tests.txt').open('w') as log:
        subprocess.run([sys.executable,'-m','unittest','discover','-s',str(Path(__file__).parent),
            '-p','test_afw_history_sequence.py'],check=True,stdout=log,stderr=subprocess.STDOUT)
    write(BASE/'sequence-tests.json',dict(passed=True,testCases=9))


def analyze(rows,execution_complete,eye_mask=3):
    eyes=tuple(e for e in (0,1) if eye_mask & (1<<e))
    if eye_mask not in (1,2,3):return dict(complete=False,wholePipelineReady=False,performanceMeasured=False)
    rows=list(rows)
    ends=[(run,r) for run,r in rows if r.get('event')=='frame_end' and r.get('colorFrame') is True]
    keys=[(run,r['frame']) for run,r in ends]
    ordered=keys
    complete=execution_complete and len(keys)==4 and len(set(keys))==4 and len({k[0] for k in keys})==1
    consecutive=complete and all(b[1]==((a[1]+1)&0xffffffff) for a,b in zip(ordered,ordered[1:]))
    frames=[];parts=[]
    if complete:
        for offset in (0,2):
            selected=set(ordered[offset:offset+2])
            part=world.analyze([(run,r) for run,r in rows if r.get('event')=='header' or (run,r.get('frame')) in selected],True,eyes)
            frames+=part['frames'];parts.append(part['complete'])
    complete=bool(complete and consecutive and all(parts));histories=[]
    for index,key in enumerate(ordered):
        selected=[r for run,r in rows if (run,r.get('frame'))==key]
        def one(event):
            hits=[r for r in selected if r.get('event')==event]
            return hits[0] if len(hits)==1 else {}
        history={}
        for event in HISTORY_EVENTS:
            row=one(event);h=row.get('history',{})
            valid=(row.get('success') is True and h.get('committed') is True and not h.get('failed',False) and
                h.get('bootstrap')==(index==0) and h.get('ready')==(index>0) and
                h.get('previousFrame')==(None if index==0 else ordered[index-1][1]))
            history[event]=bool(valid)
        shadow=one('native_screen_shadows_end').get('report',{})
        private_shadow=(shadow.get('failure')=='' and shadow.get('diagnosticNativeMaterialControl') is False and
            shadow.get('nativeMaterialControlReads')==0 and shadow.get('materialReads',0)>0 and
            shadow.get('originalComputeShader') is True and len(shadow.get('dispatches',[]))==2 and all(shadow['dispatches'][e]>0 if e in eyes else shadow['dispatches'][e]==0 for e in (0,1)))
        stream=one('depth_stream_end').get('report',{})
        private_inputs=(stream.get('nativeDepthSeeded') is False and stream.get('computeNativeSeedImages')==0 and
            stream.get('nativeRetainedColorSeeds')==0 and (index==0 or (stream.get('nativeColorInputSeeds')==0 and
            stream.get('alphaHistoryImports',0)>0 and stream.get('exposureHistoryImports',0)>0 and
            stream.get('ownedHistoryImageImports',0)>0 and stream.get('waterHistoryImports',0)>0)))
        histories.append(dict(frame=key[1],histories=history,privateShadows=bool(private_shadow),privateInputs=bool(private_inputs)))
        complete &= all(history.values()) and private_shadow and private_inputs
    return dict(complete=bool(complete),consecutiveFrames=bool(consecutive),frames=frames,historyFrames=histories,
        wholePipelineReady=False,performanceMeasured=False,
        note='Four bounded offscreen WORLD frames, private history after initial bootstrap, no native shadow-input substitution. Stage equality is tested using matched inputs; native shadow races remain separate.')


def verify():
    job=prepare();old=read(PRIOR/'verification.json');prior=read(PRIOR/'scene-job.json')
    allowed={'connectedColorFrameLimit','nativeScreenShadowMaterialControl','minimumRasterSamples','candidateDefinition'}
    assert {k:v for k,v in job.items() if k not in allowed}=={k:v for k,v in prior.items() if k not in allowed}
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
    ids=read(BASE/'tested-binaries.json');assert ids=={n:sha(INPUT/'build/vs/Release'/n) for n in ids}
    commands=read(BASE/'test-commands.json');assert len(commands)==46
    expected=set(ids)-{'OpenCompositeInput.dll'}
    capture_headers=[]
    for device in ('hardware','warp'):
        assert {c['binary'] for c in commands if c['device']==device}==expected
        m=read(BASE/f'manifest-{device}.json')
        assert m['passed'] and m['debugWarnings']==0 and m['historySequencePolicyTested'] and m['manifestSHA256']==sha(BASE/'scene-job.json')
        files=list((BASE/f'manifest-{device}.json.assets/NativePipelineCapture').glob('*/execution.jsonl'))
        assert files
        latest=max(files,key=lambda p:p.stat().st_mtime_ns)
        with latest.open() as stream:header=json.loads(next(stream))
        assert header['worldFrameQuota']==4 and header['stateLimit']==18000 and header['metadataLimitBytes']==192*1024*1024
        capture_headers.append(latest)
        c=read(BASE/f'coordinates-{device}.json');assert c['passed'] and c['debugWarnings']==0
        assert all(x['changedPixels']==0 for x in c['burleyCoordinates']['cases'] if x['candidate'])
    assert read(BASE/'sequence-tests.json')==dict(passed=True,testCases=9)
    # Pin the successful live predecessor, not only the build-time proof.
    live=[PRIOR/'world-pipeline-report.json']+list((PRIOR/'runtime').glob('*/compact-scene.jsonl'))
    sources += [Path(__file__),Path(__file__).with_name('test_afw_history_sequence.py')]
    folder=BASE/'source-snapshots';folder.mkdir(exist_ok=True);snapshots=[]
    for p in sorted(set(sources)):
        dst=folder/p.name;shutil.copyfile(p,dst);snapshots.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    local=[p for p in BASE.glob('*.json') if p.name not in ('verification.json','deployment.json')]
    local += [BASE/'capture.request',BASE/'sequence-tests.txt']+capture_headers
    write(BASE/'verification.json',dict(passed=True,baseline=old['baseline'],sourceFiles=snapshots,
        assets=[dict(path=str(p),sha256=sha(p)) for p in local+live],reusedAssets=list(assets.values()),
        candidateInputSHA256=ids['OpenCompositeInput.dll'],jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))
    print('V254 verified: four-frame private-history batch, no native shadow material control, full regression passed.')


def deploy():
    configure();assert not MARKER.exists();capture.deploy()
    path=BASE/'deployment.json';receipt=read(path);receipt['created'].append(str(MARKER))
    receipt.update(offscreenCompactScene=True,captureTrigger='world-menu-cycle-v1',connectedFrame=False,performanceMeasured=False)
    write(path,receipt);shutil.copyfile(BASE/'scene-job.json',MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(MARKER)==sha(BASE/'scene-job.json');print('V254 history test armed; Skyrim was not launched.')


def collect():
    configure();capture.collect();execution=read(BASE/'execution-report.json');rows=[]
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):rows += [(path.parent.name,json.loads(line)) for line in path.open()]
    result=analyze(rows,bool(execution['runs']) and all(r['sampledPhasesComplete'] for r in execution['runs']))
    headers=[r for _,r in rows if r.get('event')=='header'];job=read(BASE/'scene-job.json')
    for name in ('burley','deferred'):
        result[f'applied{name.title()}Cameras']=bool(headers) and all(r.get(f'{name}CoordinateCameras')==job[f'{name}CoordinateProgram']['cameras'] for r in headers)
        result['complete'] &= result[f'applied{name.title()}Cameras']
    write(BASE/'history-sequence-report.json',result);print('V254 private history sequence:',result['complete'])


def restore():configure();capture.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
