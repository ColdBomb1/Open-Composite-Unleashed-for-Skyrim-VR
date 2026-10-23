"""Freeze scoped V147 allocation/dispatch checks; not live pipeline readiness."""
from datetime import datetime
import json
from pathlib import Path
import shutil
from prepare_afw_owned_targets import BASE
from verify_afw_compact_boundaries import ROOT, INPUT, baseline, installed_sources, sha

def read(path):
    return json.loads(path.read_text(encoding='utf-8'))

def verify():
    original=baseline(); sources=installed_sources()
    plan=read(BASE/'owned-targets.json')
    assert plan['nativeTargetCount']==109 and not plan['unresolvedNativeSlots']
    assert plan['targetClasses']=={'1':70,'2':39} and plan['coOutputTargets']==[68,69,70,71,72,73]
    assert not plan['wholePipelineReady'] and not plan['providerCreationQualified']
    for path_key,hash_key in [('capture','captureSHA256'),('creationEvidence','creationSHA256'),('cameraBank','cameraBankSHA256')]:
        assert sha(Path(plan[path_key]))==plan[hash_key]
    assets=[BASE/name for name in ('owned-targets.json','shadow-camera-job.json','shadow-camera-results.jsonl','shadow-dispatch-job.json')]
    shadows=read(BASE/'shadow-dispatch-job.json'); job=read(BASE/'shadow-camera-job.json')
    results=[json.loads(line) for line in (BASE/'shadow-camera-results.jsonl').read_text().splitlines()]
    assert len(results)==2 and len(shadows['cases'])==14
    for result in results:
        request=next(r for r in job['requests'] if r['ordinal']==result['ordinal'])
        assert result['recipe']==request['recipe'] and result['native']['matched'] and 'error' not in result
        assets.append(Path(request['nativeBytecodeFile']))
        assert sha(assets[-1])==request['nativeSHA256']
        for variant in result['variants']:
            assert variant['compiled'] and variant['compatibleABI']
            assets.append(Path(variant['bytecodeFile']));assert sha(assets[-1])==variant['sha256']
    for case in shadows['cases']:
        assets.append(Path(case['cpuPath']));assert sha(assets[-1])==case['cpuSHA256']
    for device in ('hardware','warp'):
        target=read(BASE/f'{device}.json');shadow=read(BASE/f'shadow-{device}.json')
        assert target['passed'] and target['actualDescriptorRules']==109 and target['fixtureMRTs']==8
        assert target['pixelsCompared']==10282 and target['negativeChecks']==154
        assert shadow['passed'] and shadow['capturedDispatches']==14 and shadow['pixelsCompared']==57200
        assert shadow['negativeChecks']==46 and len(shadow['cases'])==8
        for result in (target,shadow):
            assert result['device']==device and result['debugWarnings']==0
            assert not result['wholePipelineReady'] and not result['performanceMeasured']
        assets += [BASE/f'{device}.json',BASE/f'shadow-{device}.json']
    # V145 remains a historical proof. Check its frozen sources and assets,
    # rather than rewriting it to match later capture/CMake edits.
    old=ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v145-pipeline-domain/verification.json'
    receipt=read(old);assert receipt['passed'] and not receipt['wholePipelineReady']
    for item in receipt['sourceFiles']:assert sha(Path(item['snapshot']))==item['sha256']
    for item in receipt['assets']+receipt['proofs']+[receipt['binary']]:assert sha(Path(item['path']))==item['sha256']
    assets.append(old)
    for name in ('OCUAFWCompactTargetRegistryTests','OCUAFWCompactShadowDispatchTests','OCUAFWCompactCatalogReplay'):
        assets.append(INPUT/f'build/vs/Release/{name}.exe')
    paths=[INPUT/'src'/p for p in ('AFWCompactTargetRegistry.h','AFWCompactShadowDispatch.h','vendor/AFWBendDispatch.h',
        'AFWCompactNativePost.h','AFWCompactRasterPass.h','AFWCompactWorkDomain.h')]
    paths += [INPUT/'tests'/p for p in ('AFWCompactTargetRegistryTests.cpp','AFWCompactShadowDispatchTests.cpp','AFWCompactFeatureFixture.h','vendor/bend_sss_cpu.h')]
    paths += [Path(__file__).with_name(p) for p in ('prepare_afw_owned_targets.py','prepare_afw_owned_shadows.py',
        'verify_afw_owned_pipeline.py','afw_native_targets.py','test_afw_native_targets.py')]
    snapshots=BASE/'source-snapshots';snapshots.mkdir(exist_ok=True)
    source_files=[]
    for path in paths:
        snapshot=snapshots/path.name;shutil.copyfile(path,snapshot)
        source_files.append(dict(path=str(path),snapshot=str(snapshot),sha256=sha(path)))
    report=dict(passed=True,verified=datetime.now().isoformat(),baseline=original['files'],
        installedSourcesUnchanged=len(sources),sourceFiles=source_files,
        assets=[dict(path=str(p),sha256=sha(p)) for p in sorted(set(assets))],
        wholePipelineReady=False,providerCreationQualified=False,performanceMeasured=False,gameLaunched=False)
    (BASE/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print('V147 verified: 109 target rules, 14 native shadow dispatches, hardware/WARP images; no live readiness')

def validate_receipt():
    path=BASE/'verification.json';report=read(path)
    assert report['passed'] and not report['wholePipelineReady'] and not report['performanceMeasured']
    for item in report['sourceFiles']:
        assert sha(Path(item['path']))==sha(Path(item['snapshot']))==item['sha256']
    for item in report['assets']:assert sha(Path(item['path']))==item['sha256']
    return dict(path=str(path),sha256=sha(path))

if __name__=='__main__':verify()
