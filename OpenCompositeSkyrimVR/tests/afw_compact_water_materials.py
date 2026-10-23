"""V191: offscreen single-eye water materials with owned refraction and reflection inputs."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import afw_compact_water_inputs as previous
import hashlib
import struct
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v191-water-materials'
PRIOR = previous.BASE
reflection = previous.reflection
trace = previous.trace
read, write = previous.read, previous.write


WATER = {
    'c742f2f303a5cf8aa7c5a1f56dd565958a1d5533018f5165b5e51dd4083a4d73',
    '040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681'}


def analyze():
    BASE.mkdir(exist_ok=True)
    result = read(PRIOR/'water-input-report.json')
    assert len(result['runs']) == 1 and len(result['runs'][0]['frames']) == 2
    evidence = []
    for f in result['runs'][0]['frames']:
        w = f['waterInputs']; d = f['streamReport']
        assert f['complete'] and not d['failures'] and not d['allocationFailure']
        assert w['materialDraws'] == w['readyMaterialDraws'] == 77 and w['copies'] == 1
        evidence.append(dict(frame=f['frame'], waterInputs=w, failures=d['failures']))
    write(BASE/'v190-evidence.json', dict(frames=evidence, performanceMeasured=False,
        conclusion='All observed water inputs available. No visible water-mask coverage: water appearance remains untested.'))
    write(PRIOR/'interpretation.json', read(BASE/'v190-evidence.json'))


def sources():
    BASE.mkdir(exist_ok=True)
    shutil.copytree(reflection.BASE/'overlay', BASE/'overlay', dirs_exist_ok=True)
    shutil.copyfile(INPUT/'shaders/AFWCompactWaterSampling.hlsli', BASE/'overlay/AFWCompactWaterSampling.hlsli')
    source = (reflection.BASE/'overlay/Water.hlsl').read_text()
    marker = 'float3 GetWaterSpecularColor('
    assert source.count(marker) == 1
    source = source.replace(marker, '#include "AFWCompactWaterSampling.hlsli"\n\n'+marker)
    assert source.count('FrameBuffer::DynamicResolutionParams2.xy * input.HPosition.xy') == 5
    source = source.replace('FrameBuffer::DynamicResolutionParams2.xy * input.HPosition.xy',
                            'FrameBuffer::DynamicResolutionParams2.xy * AFWWaterPosition(input.HPosition.xy)')
    source = source.replace('Stereo::ConvertToStereoUV(refractionUvRaw, eyeIndex)', 'AFWWaterPack(refractionUvRaw, eyeIndex)')
    source = source.replace('Stereo::ConvertFromStereoUV(refractionUvRaw, eyeIndex, 1)', 'AFWWaterUnpack(refractionUvRaw, eyeIndex, 1)')
    source = source.replace('Stereo::ConvertFromStereoUV(depthOffset, eyeIndex, 1)', 'AFWWaterUnpack(depthOffset, eyeIndex, 1)')
    source = source.replace('DepthTex.Load(float3(screenPosition, 0))', 'DepthTex.Load(float3(AFWWaterDepthPixel(screenPosition), 0))')
    source = source.replace('DepthTex.Load(float3(refractionScreenPosition, 0))', 'DepthTex.Load(float3(AFWWaterDepthPixel(refractionScreenPosition), 0))')
    source = source.replace('FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(ssrReflectionUv)', 'AFWWaterSSRUV(AFWWaterDR(ssrReflectionUv))')
    source = source.replace('FrameBuffer::GetDynamicResolutionAdjustedScreenPosition(refractionUvRaw)', 'AFWWaterColorUV(AFWWaterDR(refractionUvRaw))')
    (BASE/'overlay/Water.hlsl').write_text(source)
    write(BASE/'overlay-manifest.json', dict(overlayFiles=[dict(path=p.relative_to(BASE/'overlay').as_posix(), sha256=sha(p))
        for p in sorted((BASE/'overlay').rglob('*')) if p.is_file()]))
    job = read(reflection.SHADOW/'camera-job.json'); catalog = read(reflection.CATALOG/'all-replay-job.json')
    job['requests'] = []
    for h in sorted(WATER):
        r = next(r for r in catalog['requests'] if r['nativeSHA256'] == h)
        r['nativeBytecodeFile'] = str(reflection.CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{h}.dxbc')
        job['requests'].append(r)
    job['bytecodeOutput'] = str(BASE/'camera-bytecode'); write(BASE/'camera-job.json', job)


def compile():
    sources()
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'), str(reflection.NATIVE), str(BASE/'overlay'),
        str(BASE/'camera-job.json'), str(BASE/'overlay-manifest.json'), str(BASE/'camera-results.jsonl')], check=True)


def prepare():
    BASE.mkdir(exist_ok=True)
    job = read(PRIOR/'scene-job.json')
    rows = [json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows) == 2
    for r in rows:
        h = r['native']['reproducedSHA256']; assert h in WATER and r['native']['matched'] and 'error' not in r
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        program = next(p for p in job['programs'] if p['original']['sha256']==h)
        program.update(cameras=[dict(path=v['bytecodeFile'], sha256=v['sha256']) for v in r['variants']],
            recipe=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest())
    tree = {}
    for root in (reflection.NATIVE, BASE/'overlay'):
        for p in root.rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'): tree[p.relative_to(root).as_posix()] = p
    payload = b''
    for name,p in sorted(tree.items()):
        b = name.encode(); payload += struct.pack('<I',len(b))+b+bytes.fromhex(sha(p))
    job['sourceTree'] = hashlib.sha256(payload).hexdigest()
    job['candidateDefinition'] = 'V191 offscreen water materials with owned refraction, depth and SSR; partial color audited before native-seeded water blend'
    job['probeWaterMaterials'] = True
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json','capture.request'): shutil.copyfile(PRIOR/n,BASE/n)
    return job


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 191; trace.census.ARTIFACT = BASE; trace.census.verify = verify


def tests():
    prepare()
    names = ['OpenCompositeInput.dll', 'OCUAFWCompactReflectionTests.exe', 'OCUAFWCompactManifestTests.exe',
        'OCUAFWCompactWaterInputTests.exe', 'OCUAFWCompactWaterSamplingTests.exe', 'OCUAFWCompactHDRTests.exe', 'OCUAFWCompactVolumetricTests.exe', 'OCUAFWCompactPostChainTests.exe',
        'OCUAFWCompactSceneTrialTests.exe', 'OCUAFWCompactDepthChainTests.exe', 'OCUAFWCompactComputeChainTests.exe']
    ids = {n:sha(INPUT/'build/vs/Release'/n) for n in names}
    for device in ('hardware', 'warp'):
        jobs = [('OCUAFWCompactWaterSamplingTests.exe', [INPUT/'shaders', BASE/f'water-sampling-{device}.json']),
            ('OCUAFWCompactWaterInputTests.exe', [BASE/f'water-inputs-{device}.json']),
            ('OCUAFWCompactReflectionTests.exe', [BASE/'scene-job.json', BASE/f'reflections-{device}.json']),
            ('OCUAFWCompactManifestTests.exe', [BASE/'scene-job.json', reflection.SHADOW/'scene-job.json', BASE/f'manifest-{device}.json']),
            ('OCUAFWCompactHDRTests.exe', [BASE/'scene-job.json', BASE/f'bloom-chain-{device}.json']),
            ('OCUAFWCompactVolumetricTests.exe', [BASE/'scene-job.json', BASE/f'volumetric-{device}.json']),
            ('OCUAFWCompactPostChainTests.exe', [BASE.parent/'v184-hdr-chain/scene-job.json', BASE/f'post-chain-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe', [BASE/f'scene-{device}.json']),
            ('OCUAFWCompactSceneTrialTests.exe', [BASE/f'scene-r32-{device}.json', 'r32']),
            ('OCUAFWCompactDepthChainTests.exe', [BASE/f'depth-chain-{device}.json']),
            ('OCUAFWCompactComputeChainTests.exe', [BASE/f'compute-chain-{device}.json', reflection.NATIVE,
                reflection.BASE/'overlay', BASE.parent/'v167-connected-raster-phase/overlay'])]
        for exe, args in jobs:
            subprocess.run([str(INPUT/'build/vs/Release'/exe), device, *map(str, args)], check=True)
    controls = []
    source = (INPUT/'shaders/AFWCompactWaterSampling.hlsli').read_text()
    bad_sources = {
        'wrong-eye-origin': source.replace('AFW_COMPACT_EYE * round(0.5 / VPOSOffset.x)', '0.0'),
        'wrong-odd-width': source.replace('/ ceil(nativeWidth * 0.5);', '/ (nativeWidth * 0.5);'),
        'wrong-load-rounding': source.replace('int2 pixel = int2(packedPixel);', 'int2 pixel = int2(round(packedPixel));')}
    for device in ('hardware','warp'):
        for name, text in bad_sources.items():
            folder = BASE/'negative-controls'/name; folder.mkdir(parents=True,exist_ok=True)
            (folder/'AFWCompactWaterSampling.hlsli').write_text(text)
            result = subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactWaterSamplingTests.exe'),device,str(folder),str(folder/'report.json')],capture_output=True,text=True)
            assert result.returncode != 0 and 'water coordinate oracle' in result.stderr
            controls.append(dict(device=device, case=name, exitCode=result.returncode, diagnostic=result.stderr.strip()))
    write(BASE/'sampling-negative-controls.json', controls)
    assert ids == {n:sha(INPUT/'build/vs/Release'/n) for n in names}
    write(BASE/'tested-binaries.json', ids)


def verify():
    job = prepare(); prior = read(PRIOR/'verification.json')
    deployment = read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status'] == 'deployed':
        originals = {x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p = Path(item['path']); old = originals.get(str(p))
            if old:
                assert sha(Path(old['backup'])) == old['sha256'] == item['sha256']
                assert sha(p) == deployment['candidateInputSHA256' if p.suffix == '.dll' else 'testIniSHA256']
            else: assert sha(p) == item['sha256']
        assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    else: baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == trace.census.ORIGINAL_CS
    installed = installed_sources()
    changed = {'AFWCompactDepthStream.h', 'AFWCompactSceneTrial.h', 'AFWCompactSceneInputs.h', 'CMakeLists.txt', 'AFWCompactWaterInputs.h', 'AFWCompactWaterInputTests.cpp'}
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in changed: assert sha(Path(item['path'])) == item['sha256'], item['path']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values(): assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert len(job['programs']) == 122 and job['probeWaterMaterials']
    for p,o in zip(job['programs'],old['programs']):
        assert p['original'] == o['original']
        if p['original']['sha256'] not in WATER: assert p == o
    assert (job['width'], job['height']) == (7294, 3647)
    assert job['connectedReflections'] and job['connectedAlphaHistory'] and job['connectedExposureHistory'] and job['probeWaterInputs']
    assert job['connectedColorTargets'] == old['connectedColorTargets']
    for p in job['programs']:
        for code in [p['original'], *p['cameras']]: assert sha(Path(code['path'])) == code['sha256']
    reports = []
    for device in ('hardware', 'warp'):
        for prefix in ('water-sampling', 'water-inputs', 'reflections', 'manifest', 'bloom-chain', 'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain'):
            path = BASE/f'{prefix}-{device}.json'; r = read(path); reports.append(path)
            assert r['passed'] and r['debugWarnings'] == 0
            if prefix == 'water-sampling': assert r['cases'] >= 288 and r['independentOracle']
            if prefix == 'water-inputs':
                assert len(r['cases']) == 2 and r['negativeCases'] >= 44 and r['nativeInputsPoisoned'] and r['copyMomentVerified']
            if prefix == 'manifest':
                assert r['programs'] == 122 and r['createdShaders'] == 366 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
            if prefix == 'reflections':
                assert r['samplerCases'] == 64 and r['negativeCases'] >= 66 and r['alphaHistoryCases'] == 4
                assert r['independentNativeOracle'] and r['nativeInputsPoisoned']
            if prefix == 'bloom-chain':
                assert r['exposureHistoryCases'] == 4 and r['negativeCases'] >= 116 and r['nativeIntermediatePoisoned']
    assert len(read(BASE/'sampling-negative-controls.json')) == 6
    for name, h in read(BASE/'tested-binaries.json').items(): assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__), INPUT/'src/AFWCompactWaterInputs.h', INPUT/'tests/AFWCompactWaterInputTests.cpp', INPUT/'CMakeLists.txt', INPUT/'src/AFWCompactWaterCoverage.h', INPUT/'shaders/AFWCompactWaterSampling.hlsli', INPUT/'tests/AFWCompactWaterSamplingTests.cpp'}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v190-evidence.json','camera-job.json','camera-results.jsonl','overlay-manifest.json','sampling-negative-controls.json')]
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()] + list((BASE/'camera-bytecode').rglob('*.dxbc'))
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V191 verified: compact refraction producer, water input audit, and inherited pipeline checks.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedExposureHistory=True, probeWaterInputs=True, probeWaterMaterials=True, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V191 armed; no game launch.')


def collect():
    configure(); trace.collect(); runs = []
    for path in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows = [json.loads(l) for l in path.open()]; frames = []
        for row in rows:
            if row['event'] != 'depth_stream_end' or not row['report']['waterInputs']['materialDraws']: continue
            d = row['report']; water = d['waterInputs']
            frames.append(dict(frame=row['frame'], waterInputs=water, waterMaterials=d['waterMaterials'], streamReport=d,
                visibleWaterExercised=bool(d['waterMaterials']['audit']) and all(x.get('comparison',{}).get('maskPixels',0)>0 for x in d['waterMaterials']['audit']),
                complete=bool(d['waterMaterials']['audit']) and all(x.get('available',False) for x in d['waterMaterials']['audit']) and d['waterMaterials']['draws']==water['materialDraws'] and not d['waterMaterials']['failed'] and not d['failures'] and not d['allocationFailure'] and d['mainValid'] and not water['failed'] and water['copies']>0 and water['materialDraws']==water['readyMaterialDraws'] and
                    water['audit'] is not None and all(x['available'] for x in water['audit']['refraction']) and water['audit']['nativeWaterMask']['available']))
        runs.append(dict(path=str(path), frames=frames))
    write(BASE/'water-material-report.json', dict(runs=runs, performanceMeasured=False))


def restore():
    configure(); trace.census.restore()


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('action', choices=('analyze', 'compile', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[p.parse_args().action]()
