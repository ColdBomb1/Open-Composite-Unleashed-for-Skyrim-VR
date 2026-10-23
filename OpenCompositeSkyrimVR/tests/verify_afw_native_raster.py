"""Freeze V151 native cache/post evidence, without claiming live readiness."""
from datetime import datetime
import json
from pathlib import Path
import shutil
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha
from verify_afw_provider_creation import validate_receipt as validate_provider
from prepare_afw_native_ssr import BASE, chunks, rebuild, prepare_eye, container_hash
from prepare_afw_native_occlusion import prepare as prepare_occlusion


def read(path):
    return json.loads(Path(path).read_text())


def verify():
    original=baseline();sources=installed_sources();provider=validate_provider()
    capture_base=BASE.parent/'v150-native-execution'
    capture_report=read(capture_base/'execution-report.json')
    assert read(capture_base/'deployment.json')['status']=='restored'
    runs=[r for r in capture_report['runs'] if r['sampledPhasesComplete']]
    assert len(runs)==1
    run=runs[0];summary=run['summary'];origins=run['allocationCreationWitness']
    assert run['sampledFramesClosed'] and not run['parseErrors'] and not run['binaryErrors'] and not run['nativeTargetOwnershipErrors']
    assert summary['phaseFrames'][3:5]==[2,2] and not summary['failed']
    assert summary['allocationWitnesses']==416 and summary['programs']==176
    for key in ('allocationWitnessRejected','allocationWitnessDuplicates','cpuConstantMissing','geometryMissing',
                'instanceParameterMissing','layoutMissing','namedGlobalMissing','unavailableBoundMetadata','unknownBoundStages'):
        assert summary[key]==0,key
    assert origins['closedOutputResources']==103 and origins['creationLinkedOutputs']==101
    assert origins['missingOutputOrigins']==[2629,2633] and not origins['errors']
    assets=[capture_base/'execution-report.json',Path(run['path'])/'execution.jsonl',BASE/'copy-targets.json',
            BASE/'static-post-test.json',BASE/'static-post-job.json',BASE/'static-post-manifest.json',
            BASE/'static-post-result.jsonl',BASE/'native-ssr.json',BASE/'native-occlusion.json',
            BASE/'DxilHash.reference.cpp',BASE/'DxilHash.LICENSE.TXT']
    proof=read(BASE/'copy-targets.json')
    assert proof['passed'] and proof['modeledCalls'] and not proof['wholePipelineReady']
    assert proof['captureSHA256']==sha(Path(run['path'])/'execution.jsonl')
    assert len(proof['nativeCopies'])==2 and [x['target'] for x in proof['nativeCopies']]==[1,12]
    assert all(len(x['runs'])==4 for x in proof['nativeCopies'])
    assert sha(Path(proof['engineCode']))==proof['engineCodeSHA256']
    assert sha(Path(proof['desktopHDR']['module']))==proof['desktopHDR']['sha256']
    assert len(proof['desktopHDR']['exactCodeMatches'])==2
    for item in proof['desktopHDR']['exactCodeMatches']:
        p=Path(item['bytecodeFile']);assert sha(p)==item['sha256'];assets.append(p)
    static=read(BASE/'static-post-result.jsonl')
    assert static['native']['matched'] and static['native']['compiled']
    assert static['native']['nativeSHA256']==static['native']['reproducedSHA256']
    for item in static['variants']:
        p=Path(item['bytecodeFile']);assert item['compiled'] and item['compatibleABI'] and sha(p)==item['sha256'];assets.append(p)
    manifest=read(BASE/'static-post-manifest.json')
    for item in manifest['overlayFiles']:
        p=BASE/'static-post-overlay'/item['path'];assert sha(p)==item['sha256'];assets.append(p)
    static_job=read(BASE/'static-post-test.json')
    for name in ('native','vertex'):
        p=Path(static_job[name]['path']);assert sha(p)==static_job[name]['sha256'];assets.append(p)
    rejection_checks=0
    for file,prepare,count in [('native-ssr.json',prepare_eye,26),('native-occlusion.json',prepare_occlusion,5)]:
        job=read(BASE/file);source=Path(job['native']['path']);code=source.read_bytes();assert sha(source)==job['native']['sha256']
        assert rebuild(chunks(code))==code and container_hash(code[20:])==code[4:20]
        assets.append(source)
        for item in job['variants']:
            generated=prepare(code,item['eye']);p=Path(item['path'])
            assert generated[0]==p.read_bytes() and sha(p)==item['sha256'] and len(generated[1])==count
            assert container_hash(generated[0][20:])==generated[0][4:20];assets.append(p)
        for bad,eye in ((code,2),(code,-1),(b'',0),(code[:-1],0),(code[:-1]+bytes([code[-1]^1]),0)):
            try:prepare(bad,eye)
            except ValueError:rejection_checks+=1
            else:raise AssertionError('unqualified native bytecode/eye accepted')
        if 'pixel' in job:
            p=Path(job['pixel']['path']);assert sha(p)==job['pixel']['sha256'];assets.append(p)
    statistics={}
    for device in ('hardware','warp'):
        results={}
        for role,prefix,expected in [('cache','',6),('underwater','static-',42),('blurBloom','raster-',96),
                                     ('SSR','ssr-',30),('occlusion','occlusion-',12),('depth','depth-',24)]:
            p=BASE/f'{prefix}{device}.json';r=read(p);assets.append(p)
            assert r['passed'] and r['device']==device and r['cases']==expected and r['debugWarnings']==0
            assert not r['wholePipelineReady'] and not r['performanceMeasured'];results[role]=r
        assert results['cache']['copiesIssued']==12 and results['cache']['pixelsCompared']==58616 and results['cache']['negativeChecks']==60
        assert results['underwater']['pixelsCompared']==327656 and results['underwater']['asymmetricEyePixels']==57753 and results['underwater']['maxError']==0
        assert results['blurBloom']['nativePixelsCompared']==752512 and results['blurBloom']['compactPixelsCompared']==639616
        assert results['blurBloom']['maxNativeError']<3e-4 and results['blurBloom']['maxCompactError']<3e-4
        for item in results['blurBloom']['variants']:
            p=Path(item['path']);assert sha(p)==item['sha256'];assets.append(p)
        assert results['SSR']['pixelsCompared']==227320 and results['SSR']['reflectiveHits']==46794 and results['SSR']['maxError']<3e-4
        assert results['occlusion']['visible']==78 and results['occlusion']['hidden']==90 and results['occlusion']['asymmetric']==18
        assert results['depth']['nativePixelsCompared']==21006 and results['depth']['compactPixelsCompared']==10464 and results['depth']['maxError']==0
        statistics[device]={k:{a:b for a,b in v.items() if a not in ('variants','device')} for k,v in results.items()}
    cpp=['AFWCompactCopyTargetTests','AFWStaticPostTests','AFWNativeRasterPostTests','AFWNativeSSRTests','AFWNativeOcclusionTests','AFWNativeDepthTests']
    for name in cpp:assets.append(INPUT/f'build/vs/Release/OCU{name}.exe')
    files=[INPUT/f'tests/{name}.cpp' for name in cpp]
    files += [INPUT/f'src/{name}' for name in ('AFWCompactCopyTargets.h','AFWCompactNativeBlur.h','AFWCompactNativeDepth.h','AFWCompactNativeRasterPrograms.h','AFWCompactNativeRasterPost.hlsl')]
    files += [Path(__file__).with_name(name) for name in ('prepare_afw_copy_targets.py','prepare_afw_static_post.py','prepare_afw_native_ssr.py','prepare_afw_native_occlusion.py')]
    files += [Path(__file__),INPUT/'CMakeLists.txt']
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True);source_files=[]
    for p in files:
        target=snapshots/p.name;shutil.copyfile(p,target);source_files.append(dict(path=str(p),snapshot=str(target),sha256=sha(p)))
    cs=GAME/'Data/SKSE/Plugins/CommunityShaders.dll';assert sha(cs)=='6be2086755ae69390fd956da1cc69719be481560294c8ce99885547a691a40c9'
    assert baseline()==original and installed_sources()==sources
    report=dict(passed=True,verified=datetime.now().isoformat(),provider=provider,baseline=original['files'],
        communityShadersSHA256=sha(cs),installedSourcesUnchanged=len(sources),sourceFiles=source_files,
        assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],statistics=statistics,
        nativeCodeRejections=rejection_checks,wholePipelineReady=False,performanceMeasured=False,deployed=False,
        limitations=['Synthetic GPU fixtures are not end-to-end Skyrim execution.',
                     'SSR fixtures use full dynamic resolution; temporal motion is not qualified here.',
                     'Desktop DXGI code identity is proven; direct swapchain GetBuffer identity is not captured.',
                     'SSR/occlusion draw transactions are tested in fixtures; native UI composition remains separate.',
                     'Full compact allocation, all pass routing, per-eye history, UI and direct XR submission are not live.'])
    (BASE/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print('V151 verified: native caches + underwater, blur/bloom, SSR, occlusion and depth; hardware/WARP. Not deployed; no performance claim.')


def validate_receipt():
    path=BASE/'verification.json';report=read(path)
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured'] and not report['deployed']
    assert report['provider']==validate_provider()
    for item in report['sourceFiles']:
        assert sha(Path(item['path']))==sha(Path(item['snapshot']))==item['sha256']
    for item in report['assets']:assert sha(Path(item['path']))==item['sha256']
    return dict(path=str(path),sha256=sha(path))


if __name__=='__main__':verify()
