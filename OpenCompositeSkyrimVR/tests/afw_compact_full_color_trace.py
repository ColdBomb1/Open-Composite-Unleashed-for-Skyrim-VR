"""V177: locate sparse scene outliers with full-resolution per-draw comparisons.

Offscreen verification at unchanged resolution, not a performance benchmark.
All V176 shaders are reused. Every pixel is compared; one frame-end readback.
"""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_color_trace as previous
from afw_compact_compute_temporal import summarize
import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v177-full-color-trace'
PRIOR=previous.BASE
TARGETS=[68,69,70,71,72,73,1,13]
POST={'61004d645ac1634bead7e0c049d8e4c3bffef0ff83725237e624cfa23932c867':'fog_reflections','f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6':'water_blend'}
COPY='dc0fd6b7c9b85ee86edae933d8cfbd354b8cb2377311c53017003da9efee2ed8'
POST.update({
    '61b05505ceb5c0aa70c4eeaca233d5513774c55e8a13a2a2c4a3bf26af5cfc24':'volumetric_composite',
    'db4e9b470edc46da0c52507490b21e4dbbfeb4c7d0b369023655ea144dd616e4':'refraction',
    '37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d':'tonemap',
    'eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a':'fullscreen_vr'})
POST['622b98f7c48ed59f924f1ffdff5948acb710fca80f08ceb09b9c5903be6d73f4']='ui_composite'
UI_VERTEX='6a98eaf84e45d6caff2dea483e2d4f588b3dcdc4ed71afe674f90d6130437a47'
read=settled.read


def prepare():
    BASE.mkdir(parents=True,exist_ok=True)
    prior=read(PRIOR/'verification.json')
    names=('known-programs.json','capture.request','camera-job.json','camera-results.jsonl','compiled-sources.json','overlay-manifest.json','native-copy-proof.json')
    for name in names:
        source=PRIOR/name
        assert sha(source)==next(x['sha256'] for x in prior['assets'] if Path(x['path'])==source)
        shutil.copyfile(source,BASE/name)
    for item in read(PRIOR/'overlay-manifest.json')['overlayFiles']:
        source=PRIOR/'overlay'/item['path'];assert sha(source)==item['sha256']
        dest=BASE/'overlay'/item['path'];dest.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(source,dest)
    job=read(PRIOR/'scene-job.json');assert len(job['programs'])==105
    job['connectedColorTargets']=TARGETS
    job['traceColorDraws']=True
    job['traceColorFullResolution']=True
    job['candidateDefinition']='V176 unchanged shaders with full-resolution color trace on the first world frame'
    capture=next((PRIOR/'runtime').glob('*/execution.jsonl'))
    rows=[json.loads(line) for line in capture.open()]
    old=color.TARGETS;color.TARGETS=[13]
    try:
        frames=sorted({r['frame'] for r in rows if r['event']=='frame_begin' and r['phase']==3})
        coverage={'frames':[color.producer_coverage([r for r in rows if r.get('frame',frame)==frame],job) for frame in frames]}
        assert len(coverage['frames'])==2
    finally:color.TARGETS=old
    coverage.update(capture=str(capture),captureSHA256=sha(capture))
    census.write(BASE/'producer-coverage.json',coverage)
    census.write(BASE/'scene-job.json',job)
    return job


def tests():
    prepare();binary=INPUT/'build/vs/Release'
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    for device in ('hardware','warp'):
        for name,exe in (('native-mirror','OCUAFWNativeMirrorTests.exe'),('native-resource','OCUAFWNativeResourceTests.exe'),('passive','OCUAFWNativeExecutionTests.exe')):
            scratch=BASE/(name+'-scratch-'+device+'-'+datetime.now().strftime('%Y%m%d-%H%M%S-%f'))
            subprocess.run([str(binary/exe),device,str(scratch),str(BASE/f'{name}-{device}.json')],check=True)
        for exe,args in (
            ('OCUAFWCompactResourceMapTests.exe',[device,BASE/f'resource-map-{device}.json']),
            ('OCUAFWCompactColorTraceTests.exe',[device,BASE/f'color-trace-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe',[device,BASE/'scene-job.json',BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-r32-{device}.json','r32']),
            ('OCUAFWCompactDepthChainTests.exe',[device,BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe',[device,BASE/f'compute-chain-{device}.json',native,BASE/'overlay',BASE.parent/'v167-connected-raster-phase/overlay']),
        ):subprocess.run([str(binary/exe),*map(str,args)],check=True)
        for mode in ('pattern','pattern-active'):
            subprocess.run([str(binary/'OCUAFWCompactPostChainTests.exe'),device,str(BASE/'scene-job.json'),str(BASE/f'{mode}-{device}.json'),mode],check=True)
        subprocess.run([str(binary/'OCUAFWCompactColorTraceTests.exe'),device,str(BASE/f'full-color-trace-{device}.json'),'benchmark' if device=='hardware' else 'dense'],check=True)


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
    changed={'AFWCompactColorTrace.h','AFWCompactColorTraceTests.cpp','AFWCompactRasterPhaseStore.h','CMakeLists.txt','AFWCompactSceneTrialTests.cpp','AFWReplayQueryGuard.h','AFWCompactDepthStream.h','AFWCompactConnectedCompute.h','AFWCompactCopyCompute.h','AFWCompactSceneTrial.h','AFWNativeMirror.h','AFWNativeMirrorTests.cpp','AFWNativeResourceObserver.h'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','depth-chain','compute-chain','post-chain','resource-map','passive','native-mirror','native-resource','color-trace'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested'] and r['fullResolutionColorTraceTested']
            if prefix=='depth-chain':
                assert r['nativeCoordinateScopeTested'] and r['nativePlacementNegativeCases']>=4
                assert r['nativeCoordinateExperiment'][0]['depth']['changedPixels']==0
                assert all(x['connected']['changedPixels']==0 and x['color']['maxByteDifference']<=1 for x in r['nativeCoordinateExperiment'])
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=9
                assert all(x['exact'] and x['nativeSeedImages']==1 for x in r['temporalMaskFrames'])
                assert all(e['maxError']<.005 and e['meanError']<1e-6 for e in r['activeBurley']['eyes'])
            if prefix=='color-trace':assert r['deferredOriginalTested'] and r['nativeStateRestored'] and r['paddedSourceWithoutCopies'] and r['queryCoveragePreserved']
            if prefix=='resource-map':assert r['retirementTested']
            if prefix=='post-chain':assert r['alternatingExposureInputsTested'] and r['connectedRefractionMaskTested'] and r['uiBoundaryTested'] and r['alternatingVolumetricInputsTested'] and r['finalCompositionTested'] and r['finalSourcePoisonRejected'] and r['distinctBloomRegions'] and r['scratchPressureTested'] and r['connectedPostChainTested'] and r['nativeScenePoisonRejected'] and r['distinctSSRRegions'] and r['negativeCases']>=9
            if prefix=='native-mirror':assert r['queryCoveragePolicyTested'] and r['nestedQueryTransitionsTested']==24 and r['deviceQueriesIndependent'] and r['readOnlyQueriesPreserved']
            if prefix=='passive':assert r['pixelsUnchanged']==663 and r['menuCycleTriggerTested']
    for device in ('hardware','warp'):
        p=BASE/f'full-color-trace-{device}.json';r=read(p);reports.append(p)
        assert r['passed'] and r['debugWarnings']==0 and r['fullResolutionTested'] and r['queryCoveragePreserved'] and r['cpuThresholdReferenceTested']
        assert len(r['isolatedPixels'])==4 and not r['sparse']
        if device=='hardware':
            assert r['benchmark']['width']==r['benchmark']['height']==3647
            assert r['benchmark']['estimated15120ComparisonSeconds']<20
        for mode in ('pattern','pattern-active'):
            p=BASE/f'{mode}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0 and r['patternedStageInput'] and r['width']==3647
            assert r['activeRefraction']==(mode=='pattern-active')
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactPostContracts.h',INPUT/'tests/AFWCompactResourceMapTests.cpp',INPUT/'src/AFWCompactFullscreenPass.h',INPUT/'src/AFWCompactCopyCompute.h',INPUT/'tests/AFWCompactPostChainTests.cpp',INPUT/'CMakeLists.txt'}
    paths|={INPUT/'src/AFWCompactColorTraceDense.h',INPUT/'src/AFWCompactColorTrace.h',INPUT/'tests/AFWCompactColorTraceTests.cpp',INPUT/'src/AFWCompactRasterPhaseStore.h',INPUT/'src/AFWContextMapObserver.h',INPUT/'src/AFWNativeResourceObserver.h',INPUT/'tests/AFWNativeResourceTests.cpp',INPUT/'tests/AFWNativeExecutionTests.cpp',INPUT/'src/AFWQueryCoverage.h',INPUT/'src/AFWReplayQueryGuard.h',INPUT/'src/AFWCompactConnectedCompute.h',INPUT/'src/AFWNativeMirror.h',INPUT/'tests/AFWNativeMirrorTests.cpp'}
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);files=[]
    for p in sorted(paths):
        dst=snapshots/p.name;shutil.copyfile(p,dst);files.append(dict(path=str(p),snapshot=str(dst),sha256=sha(p)))
    assets=reports+[BASE/n for n in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','overlay-manifest.json','compiled-sources.json','native-copy-proof.json')]
    assets += [Path(c['path']) for p in job['programs'] if p['original']['sha256'] in POST for c in p['cameras']]
    assets += [Path(p['original']['path']) for p in job['programs'] if p.get('connectedCompute')=='copy_region']
    assets += [Path(x['path']) for x in read(BASE/'native-copy-proof.json')['programs']]
    assets += list(BASE.glob('*.asm'))
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=prior['baseline'],
        sourceFiles=files,assets=[dict(path=str(p),sha256=sha(p)) for p in assets],reusedAssets=reused,
        installedSourcesUnchanged=len(installed),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        jobSHA256=sha(BASE/'scene-job.json'),wholePipelineReady=False,performanceMeasured=False))


def configure():
    color.TARGETS=TARGETS
    mixed.BASE=BASE;census.VERSION=177;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        nativeRasterCoordinates=True,connectedColorTargets=TARGETS,connectedColorFrameLimit=2,
        traceColorDraws=True,traceColorFullResolution=True,shaderBankUnchangedFromV176=True,
        connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V177 full-resolution color-trace test armed; no game launch.')


def collect():
    color.BASE=BASE;color.configure=configure;color.collect()
    reports=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        reports.append(dict(path=str(p),**summarize([json.loads(line) for line in p.open()])))
    census.write(BASE/'compute-chain-report.json',dict(runs=reports,wholePipelineReady=False,performanceMeasured=False))
    queries=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(line) for line in p.open()]
        queries.append(dict(path=str(p),checkpoints=[r for r in rows if r['event']=='query_checkpoint'],
            ends=[r for r in rows if r['event']=='frame_end'],
            firstFailures=[dict(frame=r['frame'],failure=r['report'].get('firstFailure')) for r in rows if r['event']=='depth_stream_end']))
    census.write(BASE/'query-state-report.json',dict(runs=queries))
    trace=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(line) for line in p.open()]
        trace += [r for r in rows if r['event'].startswith('color_trace')]
    jumps=[]
    for frame in trace:
        prior={}
        for r in frame.get('records',[]):
            key=(r['target'],r['eye']);old=prior.get(key,{})
            jumps.append(dict(frame=frame['frame'],**r,
                increaseOver01=r.get('over01',0)-old.get('over01',0),
                increaseOver05=r.get('over05',0)-old.get('over05',0),
                increaseAlpha=r.get('changedAlpha',0)-old.get('changedAlpha',0)))
            prior[key]=r
    census.write(BASE/'color-trace-report.json',dict(frames=trace,performanceMeasured=False))
    census.write(BASE/'color-trace-jumps.json',dict(
        complete=len(trace)==1 and trace[0].get('failures')==0 and bool(jumps) and
            not trace[0].get('sparse',True) and
            all(r.get('samples')==r['width']*r['height'] and r.get('nonfinite')==0 for r in jumps),
        largestIncreases=sorted(jumps,key=lambda r:(r['increaseOver05'],r['increaseOver01']),reverse=True)[:80],
        largestAlphaIncreases=sorted(jumps,key=lambda r:r['increaseAlpha'],reverse=True)[:80],
        note='Full-resolution cumulative error after each draw; increases identify candidate draws, not proof of the shader defect.'))
    cross_checks=[]
    sequences=read(BASE/'color-sequence-report.json')['sequences']
    for frame in trace:
        last={(r['target'],r['eye']):r for r in frame.get('records',[])}
        boundary=next((s for s in sequences if s['frame']==frame['frame'] and s['boundary']=='first_consumer'),None)
        if not boundary:continue
        for r in boundary['results']:
            prior=last.get((r['target'],r['eye']));comparison=r.get('comparison',{})
            if prior is None or 'changedPixels' not in comparison:continue
            cross_checks.append(dict(frame=frame['frame'],target=r['target'],eye=r['eye'],
                traceDraw=prior['draw'],traceChangedPixels=prior.get('changedPixels'),
                boundaryChangedPixels=comparison['changedPixels'],
                countsMatch=prior.get('changedPixels')==comparison['changedPixels'],
                traceMaxRGB=prior.get('maxRGB'),boundaryHDR=comparison.get('linearHDRDifference')))
    census.write(BASE/'color-trace-boundary-check.json',dict(checks=cross_checks,
        note='Cross-check final GPU trace counts against the independent CPU full-image comparison; a mismatch requires chronology/measurement investigation.'))
    post=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(line) for line in p.open()]
        frames=[]
        for end in (r for r in rows if r['event']=='depth_stream_end' and r['report'].get('computeEvents')):
            frame=end['frame']
            records=[r for r in rows if r['event']=='connected_post' and r['frame']==frame]
            complete=all(len(found:=[r for r in records if r['pass']==name])==1 and found[0].get('success') and
                {(x['output'],x['eye']) for x in found[0].get('results',[]) if x.get('available')}=={(0,0),(0,1)} for name in POST.values())
            copies=[r for r in rows if r['event']=='connected_compute' and r['frame']==frame and r['kernel']=='copy_region']
            frames.append(dict(frame=frame,bothPostComparisonsAvailable=complete,copyEvents=copies,postEvents=records,
                failures=end['report']['failures'],firstFailure=end['report'].get('firstFailure')))
        post.append(dict(path=str(p),frames=frames))
    census.write(BASE/'post-chain-report.json',dict(runs=post,wholePipelineReady=False,performanceMeasured=False))


def restore():
    configure();census.restore()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=('prepare','tests','verify','deploy','collect','restore'))
    globals()[p.parse_args().action]()
