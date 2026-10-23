"""V197: qualify the captured skinned lighting shader inactive material input."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import struct

import afw_compact_draw_bindings as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v197-skinned-material'
PRIOR = previous.BASE
reflection, trace = previous.reflection, previous.trace
read, write = previous.read, previous.write
CAPTURE = PRIOR/'runtime/144268-2173584953/execution.jsonl'
ADDED = set()

# This pair only writes unretained target18 before the first V193 failure.
# Binding the main depth image does not make a draw a depth writer.
EXCLUDED = {
    '1168fdccf1f19f4fa8877ce509d11b47bc1e08b16fb4e666c2c449f3dfb88da3',
    'd373b8d7d3bdc78b9faf42b4f89efb3ac2a17203f7d8c7931a3517b20913be9d',
}
CHANGED = {'AFWCompactInactiveInputs.h', 'AFWCompactInactiveInputTests.cpp'}
NEW_SOURCES = []
legacy = previous.legacy



def observed(job):
    """Program coverage only: this does not claim to replay captured texture contents."""
    targets = {(0, t) for t in job['connectedColorTargets']} | {(0, 88), (1, 0)}
    states, slots, frames = {}, {}, {}
    for line in CAPTURE.open():
        r = json.loads(line)
        if r['event'] == 'state':
            states[r['id']] = r
        elif r['event'] == 'native_targets':
            slots.update({s['resource']: (s['kind'], s['target']) for s in r['slots']})
        elif r['event'] == 'command' and r['phase'] == 3:
            s = states[r['state']]
            views = s.get('outputs', []) + [s.get('depth')]
            if not any(v and slots.get(v['resource']) in targets for v in views):
                continue
            # Non-instanced full-screen work has separate native-pass contracts.
            # Only stereo scene geometry is covered by this manifest scan.
            if r['kind'] not in (2, 3):
                continue
            f = frames.setdefault(r['frame'], dict(draws=0, programs=Counter(), pairs=set()))
            f['draws'] += 1
            pair = []
            for stage in ('vs', 'ps'):
                program = s.get(stage)
                h = program['sha256'] if program else None
                pair.append(h)
                if h:
                    f['programs'][h] += 1
            f['pairs'].add(tuple(pair))
            if set(pair) & EXCLUDED:
                assert set(pair) == EXCLUDED
                assert {slots.get(o['resource']) for o in s['outputs'] if o} == {(0,18)}
                assert slots.get(s['depth']['resource']) == (1,0)
            if any(h in ADDED for h in pair):
                assert r['instances'] == 2 and r['firstInstance'] == 0
                assert not any(s.get(stage) for stage in ('gs', 'hs', 'ds'))
                assert not any(s['unobservedExtraStages'])
                assert s['inputAssembler']['layoutAvailable']
    assert len(frames) == 2
    return frames


SKINNED = 'a5ad563ddfc94441d16a3f097c8133fd6e52fe7236e6d1643e09652155236a2a'
WATER = '040d2824e9509026f0b897614ebdb39da8d4aa32886409c619da7a24c9a54681'
LIGHTING = 'dfac560f6fbfa02d4e07f9af58809f68a61f96204b43c86d6521fca7322e891d'


def image_summary(item):
    c = item.get('comparison', {})
    return {**{k:item[k] for k in ('available','eye','target','output') if k in item},
        'comparison':{k:c[k] for k in ('available','width','height','format','changedPixels','maxByteDifference','linearHDRDifference',
            'writtenPixels','maskPixels','missingMaskedPixels','differentMaskedPixels','maximumMaskedError','meanMaskedError','filteredCoverageCertified') if k in c}}


def analyze():
    BASE.mkdir(exist_ok=True)
    report = read(PRIOR/'water-material-report.json'); frames = report['runs'][0]['frames']
    assert len(report['runs'])==1 and len(frames)==2
    evidence=[]
    for i,f in enumerate(frames):
        d=f['streamReport'];w=d['waterInputs'];m=d['waterMaterials']
        assert not f['complete'] and not d['allocationFailure'] and w['materialDraws']==78
        if i==0:
            assert m['draws']==w['readyMaterialDraws']==78 and not m['failed'] and not w['failed']
            assert d['firstFailure']['reason']=='material_alias_unproven' and d['firstFailure']['ps']==SKINNED
            assert all(a['comparison']['missingMaskedPixels']==0 for a in m['audit'])
        else:
            assert d['firstFailure']['reason']=='reflection_alpha_history_provenance'
        evidence.append(dict(frame=f['frame'],draws=d['draws'],mainValid=d['mainValid'],firstFailure=d['firstFailure'],
            failures=d['failures'],water={k:w[k] for k in ('copies','snapshots','failed','failures','materialDraws','readyMaterialDraws')},
            waterMaterials={k:m[k] for k in ('draws','failed','blendConnected')},
            waterComparison=[image_summary(a) for a in m['audit']],
            refractionComparison=[image_summary(a) for a in w['audit']['refraction']] if w['audit'] else [],
            materialInputAliases=d['materialInputAliases'],alphaHistory=d['alphaHistory'],exposureHistory=d['exposureHistory']))
    states,slots,hits,water,first={}, {}, {}, {}, {}
    mutations,samples={},{}
    descriptorEvidence=[]
    for line in CAPTURE.open():
        r=json.loads(line)
        if r['event']=='state': states[r['id']]=r
        elif r['event']=='native_targets': slots.update({v['resource']:(v['kind'],v['target']) for v in r['slots']})
        if r['event']=='resource_operation' and r.get('destination'):
            if r['operation']!='Map' or r.get('mapType')!=1: mutations[r['destination']]=r['order']
        if r['event']!='command':continue
        for sample in r.get('constantSamples',[]):
            if sample.get('cpuContents',{}).get('available'):samples[sample['resource']]=(sample,mutations.get(sample['resource']),r['ordinal'])
        if r['phase']!=3 or r['kind'] not in (2,3):continue
        st=states[r['state']];ps=st.get('ps')
        if not ps:continue
        h=ps['sha256'];views={v['slot']:v.get('view') for v in ps['bindings'] if v['type']==2}
        if h==WATER:
            assert views.get(1) is not None
            water[r['frame']]=water.get(r['frame'],0)+1
        v=views.get(6)
        if not v or slots.get(v['resource'])!=(0,109):continue
        counts=hits.setdefault(h,{});counts[r['frame']]=counts.get(r['frame'],0)+1
        first.setdefault(h,dict(frame=r['frame'],command=r['ordinal'],view=v))
        if h==SKINNED:
            cb=next(v for v in ps['bindings'] if v['type']==0 and v['slot']==4)
            sample=samples.get(cb['resource'])
            # An earlier snapshot has an intervening write: explicitly record
            # it as unavailable, never substitute stale descriptor contents.
            assert sample is None or sample[1]!=mutations.get(cb['resource'])
            descriptorEvidence.append(dict(frame=r['frame'],command=r['ordinal'],resource=cb['resource'],
                available=False,reason='no current CPU snapshot; last sampled upload has intervening write',
                lastMutation=mutations.get(cb['resource']),lastSampleCommand=sample[2] if sample else None))
    assert set(hits)=={WATER,LIGHTING,SKINNED} and len(water)==2 and all(n==78 for n in water.values())
    assert all(n==4 for n in hits[SKINNED].values()) and len(descriptorEvidence)==8
    stages=[]
    for line in (CAPTURE.parent/'compact-scene.jsonl').open():
        r=json.loads(line)
        if r['event'] in ('color_sequence','connected_compute','connected_post'):
            stages.append(dict(frame=r['frame'],stage=r.get('pass',r.get('kernel',r['event'])),
                results=[image_summary(e) for e in r['results']]))
    result=dict(frames=evidence,capturedAliases=hits,firstAliases=first,waterNativeBindingsPreserved=water,
        descriptorEvidence=descriptorEvidence,stageImageDifferences=stages,
        capture=str(CAPTURE),captureSHA256=sha(CAPTURE),performanceMeasured=False,
        conclusion='V196 restores all native water bindings and completes 78 water draws in the first frame with no missing mask pixels. A later skinned-lighting t6 alias needs the same dynamic emissive guard, qualified against its exact programs. Alpha/exposure and second-frame water failures cascade from the incomplete first frame. Pixel differences already precede the refraction snapshot; water blend/history and full pixel correctness remain unresolved.')
    write(BASE/'v196-evidence.json',result);write(PRIOR/'interpretation.json',result)
    source_review()


def source_review():
    import re
    from prepare_afw_native_ssr import disassemble,instructions
    folder=BASE/'shader-review';folder.mkdir(exist_ok=True)
    program=next(p for p in read(PRIOR/'scene-job.json')['programs'] if p['original']['sha256']==SKINNED)
    result=[]
    for variant,item in zip(('native','left','right'),[program['original'],*program['cameras']]):
        code=Path(item['path']).read_bytes();assert hashlib.sha256(code).hexdigest()==item['sha256']
        assembly=disassemble(code);lines=instructions(assembly)
        indices=[i for i,l in enumerate(lines) if ' t6.' in l or ' t6,' in l]
        assert len(indices)==1
        i=indices[0];guard=lines[i-3:i+1]
        match=re.fullmatch(r'ubfe (r[0-9]+\.[xyzw]), l\(6\), l\(24\), cb4\[0\]\.y',guard[0]);assert match,guard
        reg=match[1];assert guard[1]==f'ieq {reg}, {reg}, l(2)' and guard[2]==f'if_nz {reg}'
        assert guard[3].startswith('sample_indexable') and ' t6.' in guard[3]
        dst=folder/f'skinned-{variant}.asm';dst.write_text(assembly)
        result.append(dict(variant=variant,bytecode=str(item['path']),sha256=item['sha256'],guard=guard,assembly=str(dst),assemblySHA256=sha(dst)))
    write(BASE/'skinned-source-review.json',dict(program=SKINNED,variants=result,
        condition='((PixelShaderDescriptor >> 24) & 63) == 2',descriptorCB=4,descriptorByteOffset=4,
        scope='Unique t6 access and its immediately dominating guard verified in all three exact executables. Runtime guard must read current bound descriptor; captured value unavailable after intervening write.',
        fullMaterialPixelComparison=False))


def prepare():
    BASE.mkdir(exist_ok=True)
    job = read(PRIOR/'scene-job.json')
    job['candidateDefinition'] = 'V197 skinned lighting inactive-input contract; offscreen water comparison with native headset output'
    write(BASE/'scene-job.json', job)
    for n in ('known-programs.json', 'capture.request', 'overlay-manifest.json'):
        shutil.copyfile(PRIOR/n, BASE/n)
    shutil.copytree(PRIOR/'overlay', BASE/'overlay', dirs_exist_ok=True)
    return job



def coverage(job):
    known = {p['original']['sha256'] for p in job['programs']}
    result = []
    for frame, f in observed(job).items():
        missing = set(f['programs']) - known - EXCLUDED
        assert not missing, missing
        assert f['draws'] < 4096 and len(f['pairs']) < 128
        result.append(dict(frame=frame, stereoSceneDraws=f['draws'], uniquePairs=len(f['pairs']),
            missingPrograms=sorted(missing), excludedUnretainedPrograms=sorted(set(f['programs']) & EXCLUDED), addedOccurrences={h:n for h,n in f['programs'].items() if h in ADDED}))
    write(BASE/'observed-program-coverage.json', dict(passed=True, frames=result,
        captureSHA256=sha(CAPTURE), completeImageReplay=False,
        limitation='Program/layout/instance coverage only. GPU image and resource-provenance correctness still require the next capture.'))


def configure():
    trace.BASE = BASE; trace.PRIOR = PRIOR
    trace.TARGETS = read(PRIOR/'scene-job.json')['connectedColorTargets']
    trace.prepare = prepare; trace.configure = configure
    trace.color.TARGETS = trace.TARGETS; trace.mixed.BASE = BASE
    trace.census.VERSION = 197; trace.census.ARTIFACT = BASE; trace.census.verify = verify


def tests():
    coverage(prepare())
    legacy.BASE = BASE
    legacy.prepare = prepare
    legacy.tests()
    checks = []
    for device in ('hardware','warp'):
        for prefix in ('scene','scene-r32'):
            folder = BASE/f'{prefix}-{device}.json.assets'
            for path in sorted(folder.glob('scissor-*.jsonl')):
                rows = [json.loads(line) for line in path.open()]
                comparisons = [r for r in rows if r['event']=='comparison']
                assert len(comparisons)==1
                eyes = comparisons[0]['results']
                counts = [e['images'][0]['nativeDrawWork']['changedPixels'] for e in eyes]
                assert all(im['available'] and im['changedBytes']==0 for e in eyes for im in e['images'])
                name = path.stem.removeprefix('scissor-')
                if name=='active-left': assert counts[0]>0 and counts[1]==0
                if name=='active-right': assert counts[0]==0 and counts[1]>0
                if name in ('active-outside','active-empty'): assert counts==[0,0]
                if name.startswith('disabled'): assert all(n>0 for n in counts)
                checks.append(dict(device=device, format=prefix, case=name, nativeChangedPixels=counts,
                    pixelsEqual=True, trace=str(path), sha256=sha(path)))
    assert len(checks)==36
    write(BASE/'scissor-native-coverage.json', checks)
    inactive_tests()


def verify():
    job = prepare(); coverage(job)
    prior = read(PRIOR/'verification.json')
    deployment = read(BASE/'deployment.json') if (BASE/'deployment.json').exists() else None
    if deployment and deployment['status'] == 'deployed':
        originals = {x['path']:x for x in deployment['originals']}
        for item in prior['baseline']:
            p = Path(item['path']); old = originals.get(str(p))
            if old:
                assert sha(Path(old['backup'])) == old['sha256'] == item['sha256']
                assert sha(p) == deployment['candidateInputSHA256' if p.suffix == '.dll' else 'testIniSHA256']
            else:
                assert sha(p) == item['sha256']
        assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    else:
        baseline()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll') == trace.census.ORIGINAL_CS
    installed = installed_sources()
    for item in prior['sourceFiles']:
        assert sha(Path(item['snapshot'])) == item['sha256']
        if Path(item['path']).name not in CHANGED:
            assert sha(Path(item['path'])) == item['sha256'], item['path']
    inherited = {x['path']:x for x in prior['assets'] + prior['reusedAssets']}
    for item in inherited.values():
        assert sha(Path(item['path'])) == item['sha256'], item['path']
    old = read(PRIOR/'scene-job.json')
    assert len(job['programs']) == 133 and job['programs'] == old['programs']
    assert {k:v for k,v in job.items() if k not in ('programs','candidateDefinition')} == {k:v for k,v in old.items() if k not in ('programs','candidateDefinition')}
    assert (job['width'], job['height']) == (7294, 3647)
    for p in job['programs']:
        for code in [p['original'], *p['cameras']]:
            assert sha(Path(code['path'])) == code['sha256']
    for p in (BASE/'overlay').rglob('*'):
        if p.is_file():
            assert sha(p) == sha(PRIOR/'overlay'/p.relative_to(BASE/'overlay'))
    reports = []
    for device in ('hardware', 'warp'):
        for prefix in ('water-sampling', 'water-inputs', 'reflections', 'manifest', 'bloom-chain', 'volumetric', 'post-chain', 'scene', 'scene-r32', 'depth-chain', 'compute-chain'):
            path = BASE/f'{prefix}-{device}.json'; r = read(path); reports.append(path)
            assert r['passed'] and r['debugWarnings'] == 0
            if prefix in ('scene','scene-r32'):
                assert r['scissorCases'] == 9 and r['scissorPixelsMatchNative'] and r['scissorStateRestored']
            if prefix == 'water-inputs':
                o = r['outputMerger']
                assert o['passed'] and o['nanDestinationPoisoned'] and o['uncoveredPoisonPreserved']
                assert o['negativeCases'] == 13 and len(o['cases']) == 24
                assert all(c['comparison']['available'] and c['comparison']['changedBytes'] == 0 for c in o['cases'])
                b = r['drawBindings']; assert b['passed'] and len(b['cases']) == 2
                assert {c['width'] for c in b['cases']} == {257,3647}
                for c in b['cases']:
                    assert c['drawsPerEye']==78 and all(c[k] for k in ('oldOrderReproduced','nativeStateRestored','earlyExitsRestored','nativeColorUnchanged'))
                    assert all(e['available'] and e['changedBytes']==0 for e in c['eyes'])
            if prefix == 'bloom-chain':
                assert len(r['cases'])==8 and r['exposureHistoryCases']==8 and r['negativeCases']>=242
                assert all(r[k] for k in ('nativeIntermediatePoisoned','independentNativeOracle','tonemapUsesOwnedExposure','connectedBloomTested','tonemapUsesOwnedBloom','ownedBloomPositiveControl'))
                assert {(c['eyeWidth'],c['dynamic'],c['sourceTarget']) for c in r['cases']} == {(w,d,t) for w in (2045,3647) for d in (0,1) for t in (1,2)}
                assert all(len(c['toneOracle'])==2 and all(e['available'] and e['maxByteDifference']<=1 for e in c['toneOracle']) for c in r['cases'])
            if prefix == 'manifest':
                assert r['programs'] == 133 and r['createdShaders'] == 399 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
    for device in ('hardware','warp'):
        path = BASE/f'inactive-inputs-{device}.json'; r = read(path); reports.append(path)
        assert r['passed'] and r['debugWarnings'] == 0 and r['actualShaderContracts'] == 3
        assert r['bindingStateRestored'] and r['negativeCases'] == 24
        assert len(r['currentDrawCases']) == 29
        assert {c['program'] for c in r['currentDrawCases']}=={WATER,LIGHTING,SKINNED}
    assert len(read(BASE/'sampling-negative-controls.json')) == 6
    checks = read(BASE/'scissor-native-coverage.json')
    assert len(checks)==36
    for case in checks:
        assert sha(Path(case['trace']))==case['sha256'] and case['pixelsEqual']
    for name, h in read(BASE/'tested-binaries.json').items():
        assert sha(INPUT/'build/vs/Release'/name) == h
    paths = {Path(x['path']) for x in prior['sourceFiles']} | {Path(__file__), *NEW_SOURCES}
    snapshots = BASE/'source-snapshots'; snapshots.mkdir(exist_ok=True); files = []
    for p in sorted(paths):
        dst = snapshots/p.name; shutil.copyfile(p, dst)
        files.append(dict(path=str(p), snapshot=str(dst), sha256=sha(p)))
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v196-evidence.json', 'skinned-source-review.json', 'observed-program-coverage.json', 'overlay-manifest.json', 'sampling-negative-controls.json')]
    assets += list((BASE/'shader-review').glob('*.asm'))
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [BASE/'scissor-native-coverage.json'] + [Path(x['trace']) for x in checks]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()] + list((BASE/'camera-bytecode').rglob('*.dxbc'))
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V197 verified: captured skinned lighting contract; full frame and water image proof still required.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedExposureHistory=True, probeWaterInputs=True,
        probeWaterMaterials=True, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V197 armed; no game launch.')


def collect():
    legacy.BASE = BASE
    legacy.configure = configure
    legacy.collect()


def restore():
    configure(); trace.census.restore()


def inactive_tests():
    exe = INPUT/'build/vs/Release/OCUAFWCompactInactiveInputTests.exe'
    h = sha(exe)
    for device in ('hardware', 'warp'):
        subprocess.run([str(exe), device, str(BASE/'scene-job.json'), str(BASE/f'inactive-inputs-{device}.json')], check=True)
    assert sha(exe) == h
    r = read(BASE/'tested-binaries.json'); r[exe.name] = h; write(BASE/'tested-binaries.json', r)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('analyze', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[parser.parse_args().action]()
