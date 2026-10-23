"""V173: close the native UI boundary and qualify alternating volumetric inputs.

Offscreen verification at unchanged resolution, not a performance benchmark.
All V173 shader variants are reused; the terminal copy uses exact native DXBC.
"""
import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import afw_compact_final_composition as previous
import afw_compact_connected_color as color
import afw_compact_settled_capture as settled
import afw_compact_mixed_depth as mixed
import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v173-ui-boundary'
PRIOR=previous.BASE
TARGETS=[68,69,70,71,72,73,1]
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
    from prepare_afw_native_ssr import disassemble, instructions
    BASE.mkdir(parents=True,exist_ok=True)
    prior=read(PRIOR/'verification.json')
    for name in ('scene-job.json','known-programs.json','capture.request','producer-coverage.json','camera-job.json','camera-results.jsonl','compiled-sources.json','overlay-manifest.json'):
        source=PRIOR/name
        assert sha(source)==next(x['sha256'] for x in prior['assets'] if Path(x['path'])==source)
        if name!='scene-job.json':shutil.copyfile(source,BASE/name)
    for item in read(PRIOR/'overlay-manifest.json')['overlayFiles']:
        source=PRIOR/'overlay'/item['path'];assert sha(source)==item['sha256']
        dest=BASE/'overlay'/item['path'];dest.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(source,dest)
    job=read(PRIOR/'scene-job.json')
    paths=[next((BASE.parent/'v136-native-execution/runtime').glob('*/unknown-dxbc/'+UI_VERTEX+'.dxbc')),
           next((BASE.parent/'v137-native-execution/runtime').glob('*/unknown-dxbc/622b98f7c48ed59f924f1ffdff5948acb710fca80f08ceb09b9c5903be6d73f4.dxbc'))]
    records=[]
    for stage,path in enumerate(paths):
        code=sha(path);assert code==path.stem
        assembly=disassemble(path.read_bytes());ops=instructions(assembly)
        expected=(['dcl_globalFlags refactoringAllowed','dcl_input v0.xyz','dcl_input v1.xy',
                   'dcl_output_siv o0.xyzw, position','dcl_output o1.xy','mov o0.xyz, v0.xyzx',
                   'mov o0.w, l(1.000000)','mov o1.xy, v1.xyxx','ret'] if stage==0 else
                  ['dcl_globalFlags refactoringAllowed','dcl_sampler s0, mode_default',
                   'dcl_resource_texture2d (float,float,float,float) t0','dcl_input_ps linear v1.xy',
                   'dcl_output o0.xyzw','sample_indexable(texture2d)(float,float,float,float) o0.xyzw, v1.xyxx, t0.xyzw, s0','ret'])
        assert ops==expected,ops
        (BASE/(code+'.asm')).write_text(assembly)
        asset=dict(path=str(path),sha256=code)
        row=dict(original=asset,cameras=[asset,asset],stage=stage,recipe=code)
        if stage==1:row.update(connectedRaster='ui_composite',probeRasterPhase=True)
        job['programs'].append(row);records.append(dict(path=str(path),sha256=code,instructions=ops))
    assert len(job['programs'])==105
    job['candidateDefinition']='V172 compact final color plus native per-eye UI composition; volumetric inputs selected from current43/44 SRV, not frame parity'
    census.write(BASE/'scene-job.json',job)
    census.write(BASE/'native-copy-proof.json',dict(programs=records,nativeInstructionsUnchanged=True))
    return job


def tests():
    prepare();binary=INPUT/'build/vs/Release'
    native=read(BASE.parent/'v145-pipeline-domain/pipeline-job.json')['nativeSource']
    for device in ('hardware','warp'):
        for exe,args in (
            ('OCUAFWCompactResourceMapTests.exe',[device,BASE/f'resource-map-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe',[device,BASE/'scene-job.json',BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe',[device,BASE/f'scene-r32-{device}.json','r32']),
            ('OCUAFWCompactDepthChainTests.exe',[device,BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe',[device,BASE/f'compute-chain-{device}.json',native,BASE/'overlay',BASE.parent/'v167-connected-raster-phase/overlay']),
        ):subprocess.run([str(binary/exe),*map(str,args)],check=True)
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
    changed={'AFWCompactPostContracts.h','AFWCompactFullscreenPass.h','AFWCompactDepthStream.h','AFWCompactPostChainTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot']))==item['sha256']
        if Path(item['path']).name not in changed:assert sha(Path(item['path']))==item['sha256'],item['path']
    reused=prior['assets']+prior['reusedAssets']
    for item in reused:assert sha(Path(item['path']))==item['sha256']
    for p in job['programs']:
        for code in [p['original'],*p['cameras']]:assert sha(Path(code['path']))==code['sha256']
    reports=[]
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32','depth-chain','compute-chain','post-chain','resource-map','passive'):
            p=BASE/f'{prefix}-{device}.json';r=read(p);reports.append(p)
            assert r['passed'] and r['debugWarnings']==0
            if prefix.startswith('scene'):assert r['twoConnectedWorldFramesTested'] and r['nativeRasterManifestTested']
            if prefix=='depth-chain':
                assert r['nativeCoordinateScopeTested'] and r['nativePlacementNegativeCases']>=4
                assert r['nativeCoordinateExperiment'][0]['depth']['changedPixels']==0
                assert all(x['connected']['changedPixels']==0 and x['color']['maxByteDifference']<=1 for x in r['nativeCoordinateExperiment'])
            if prefix=='compute-chain':
                assert r['connectedComputeChainTested'] and r['negativeCases']>=9
                assert all(x['exact'] and x['nativeSeedImages']==1 for x in r['temporalMaskFrames'])
                assert all(e['maxError']<.005 and e['meanError']<1e-6 for e in r['activeBurley']['eyes'])
            if prefix=='resource-map':assert r['retirementTested']
            if prefix=='post-chain':assert r['uiBoundaryTested'] and r['alternatingVolumetricInputsTested'] and r['finalCompositionTested'] and r['finalSourcePoisonRejected'] and r['distinctBloomRegions'] and r['scratchPressureTested'] and r['connectedPostChainTested'] and r['nativeScenePoisonRejected'] and r['distinctSSRRegions'] and r['negativeCases']>=6
            if prefix=='passive':assert sha(p)==sha(PRIOR/p.name)
    paths={Path(x['path']) for x in prior['sourceFiles']}|{Path(__file__),INPUT/'src/AFWCompactPostContracts.h',INPUT/'tests/AFWCompactResourceMapTests.cpp',INPUT/'src/AFWCompactFullscreenPass.h',INPUT/'src/AFWCompactCopyCompute.h',INPUT/'tests/AFWCompactPostChainTests.cpp',INPUT/'CMakeLists.txt'}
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
    mixed.BASE=BASE;census.VERSION=173;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy();path=BASE/'deployment.json';r=read(path)
    r['created'].append(str(mixed.MARKER));r.update(offscreenCompactScene=True,captureTrigger=settled.TRIGGER,
        nativeRasterCoordinates=True,connectedColorTargets=TARGETS,connectedColorFrameLimit=2,
        connectedFrame=False,performanceMeasured=False)
    census.write(path,r);shutil.copyfile(BASE/'scene-job.json',mixed.MARKER)
    shutil.copyfile(BASE/'capture.request',GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll',BASE/'tested-OpenCompositeInput.dll')
    assert sha(mixed.MARKER)==sha(BASE/'scene-job.json')
    print('V173 connected-post test armed; no game launch.')


def collect():
    color.BASE=BASE;color.configure=configure;color.collect()
    reports=[]
    for p in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        reports.append(dict(path=str(p),**previous.previous.previous.previous.summarize([json.loads(line) for line in p.open()])))
    census.write(BASE/'compute-chain-report.json',dict(runs=reports,wholePipelineReady=False,performanceMeasured=False))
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
