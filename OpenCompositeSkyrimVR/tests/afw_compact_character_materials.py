"""V198: qualify captured face and hair materials for the offscreen single-eye stream."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import struct

import afw_compact_skinned_material as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v198-hair-materials'
PRIOR = previous.BASE
reflection, trace = previous.reflection, previous.trace
read, write = previous.read, previous.write
CAPTURE = PRIOR/'runtime/135128-2178298109/execution.jsonl'
HAIR = '9baf6d177b3598da8ac05d77c117411b4064054292ae731ceb813377ea6256ce'
FACE = 'b15c0c53aae9c51eaf4b3d991ffa1696122a5df31f697cee70d95ab867cefd67'
ADDED = {HAIR, FACE}

# This pair only writes unretained target18 in the captured stream.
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
    report = read(PRIOR/'water-material-report.json')
    assert len(report['runs'])==1
    frames=report['runs'][0]['frames'];assert len(frames)==2
    evidence=[]
    for f in frames:
        d=f['streamReport'];w=d['waterInputs'];m=d['waterMaterials']
        assert not f['complete'] and not d['allocationFailure']
        assert d['firstFailure']['reason']=='depth_program_unknown' and d['firstFailure']['ps']==FACE
        assert w['materialDraws']==78 and not w['readyMaterialDraws'] and not m['draws']
        evidence.append(dict(frame=f['frame'],draws=d['draws'],mainValid=d['mainValid'],firstFailure=d['firstFailure'],
            failures=d['failures'],water={k:w[k] for k in ('copies','snapshots','failed','failures','materialDraws','readyMaterialDraws')},
            materialInputAliases=d['materialInputAliases'],alphaHistory=d['alphaHistory'],exposureHistory=d['exposureHistory']))
    known={p['original']['sha256'] for p in read(PRIOR/'scene-job.json')['programs']}
    coverage=observed(read(PRIOR/'scene-job.json'))
    assert set().union(*(set(f['programs'])-known for f in coverage.values()))==ADDED|EXCLUDED
    assert all(f['programs'][FACE]==2 and f['programs'][HAIR]==1 for f in coverage.values())
    states,slots,hits,copyWitness={},{},[],{}
    for line in CAPTURE.open():
        r=json.loads(line)
        if r['event']=='state':states[r['id']]=r
        elif r['event']=='native_targets':slots.update({v['resource']:(v['kind'],v['target']) for v in r['slots']})
        elif r['event']=='command':
            st=states[r['state']];ps=st.get('ps')
            if r['phase']==3 and ps and ps['sha256'] in ADDED:
                t6=next(v for v in ps['bindings'] if v['type']==2 and v['slot']==6)['view']
                hits.append(dict(frame=r['frame'],command=r['ordinal'],program=ps['sha256'],t6=t6,
                    t6Target=slots.get(t6['resource']),outputs=[slots.get(v['resource']) for v in st['outputs'] if v]))
            if r['order']==65215:
                cs=st['cs'];assert cs['sha256']=='e2b60e58b8b88ee4a0e4659fc8d4769b771e23f318da305972805a04812261d5'
                copyWitness['producer']=dict(order=r['order'],command=r['ordinal'],shader=cs['sha256'],bindings=cs['bindings'])
        elif r.get('order')==65216:
            assert r['event']=='resource_operation' and r['operation']=='CopyResource'
            assert r['source']==2209 and slots[r['destination']]==(0,1)
            copyWitness['copy']=r
    assert len(hits)==6 and len(copyWitness)==2
    assert all(h['t6Target']==(0,109) for h in hits if h['program']==HAIR)
    copyWitness['interpretation']='Burley SSS consumes invalidated main/G-buffer inputs, then its unavailable output is copied to main color. Existing ownership rejection is retained; no native-source seeding or copy relaxation.'
    result=dict(frames=evidence,capturedMaterials=hits,copyWitness=copyWitness,addedPrograms=sorted(ADDED),
        capture=str(CAPTURE),captureSHA256=sha(CAPTURE),performanceMeasured=False,
        conclusion='V197 stops earlier on two previously uncovered face/hair PS variants. The skinned-input fix and water pixel/history correctness remain unverified by this run. Add both exact programs and qualify their dynamic emissive guards together.')
    write(BASE/'v197-evidence.json',result);write(PRIOR/'interpretation.json',result)


def compile():
    import copy
    analyze()
    shutil.copytree(PRIOR/'overlay',BASE/'overlay',dirs_exist_ok=True)
    shutil.copyfile(PRIOR/'overlay-manifest.json',BASE/'overlay-manifest.json')
    job=read(ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v194-water-overwrite/camera-job.json')
    catalog=read(reflection.CATALOG/'all-replay-job.json')['requests']
    hair=copy.deepcopy(next(q for q in catalog if q['nativeSHA256']==HAIR))
    hair['nativeBytecodeFile']=str(reflection.CATALOG/'runtime/catalog-110604-1790982775685-dxbc'/f'{HAIR}.dxbc')
    # The unknown face program matches catalog recipe2073 with SPECULAR added.
    # Native reproduction is a hard requirement below, not an inferred identity.
    face=copy.deepcopy(next(q for q in catalog if q['ordinal']==2073))
    face.update(ordinal=198002,origin='reconstructed_face_specular',nativeSHA256=FACE,
        nativeBytecodeFile=str(CAPTURE.parent/'unknown-dxbc'/f'{FACE}.dxbc'))
    face['recipe']['macros'].insert(3,dict(name='SPECULAR',value=''))
    job['requests']=[hair,face];job['bytecodeOutput']=str(BASE/'camera-bytecode')
    for q in job['requests']:assert sha(Path(q['nativeBytecodeFile']))==q['nativeSHA256']
    write(BASE/'camera-job.json',job)
    subprocess.run([str(INPUT/'build/vs/Release/OCUAFWCompactCatalogReplay.exe'),str(reflection.NATIVE),str(BASE/'overlay'),
        str(BASE/'camera-job.json'),str(BASE/'overlay-manifest.json'),str(BASE/'camera-results.jsonl')],check=True)
    prepare();source_review()


def source_review():
    import re
    from prepare_afw_native_ssr import disassemble,instructions
    folder=BASE/'shader-review';folder.mkdir(exist_ok=True)
    result=[]
    for program in prepare()['programs']:
        h=program['original']['sha256']
        if h not in ADDED:continue
        variants=[]
        for variant,item in zip(('native','left','right'),[program['original'],*program['cameras']]):
            code=Path(item['path']).read_bytes();assert hashlib.sha256(code).hexdigest()==item['sha256']
            assembly=disassemble(code);lines=instructions(assembly)
            indices=[i for i,l in enumerate(lines) if ' t6.' in l or ' t6,' in l]
            assert len(indices)==1
            i=indices[0];guard=lines[i-3:i+1]
            match=re.fullmatch(r'ubfe (r[0-9]+\.[xyzw]), l\(6\), l\(24\), cb4\[0\]\.y',guard[0]);assert match,guard
            reg=match[1];assert guard[1]==f'ieq {reg}, {reg}, l(2)' and guard[2]==f'if_nz {reg}'
            assert guard[3].startswith('sample_indexable') and ' t6.' in guard[3]
            dst=folder/f'{h}-{variant}.asm';dst.write_text(assembly)
            variants.append(dict(variant=variant,bytecode=str(item['path']),sha256=item['sha256'],guard=guard,assembly=str(dst),assemblySHA256=sha(dst)))
        result.append(dict(program=h,variants=variants))
    assert len(result)==2
    write(BASE/'character-source-review.json',dict(programs=result,
        condition='((PixelShaderDescriptor >> 24) & 63) == 2',descriptorCB=4,descriptorByteOffset=4,
        scope='Unique t6 access and immediately dominating guard verified in all six exact executables. Runtime reads current descriptor and rejects unavailable/active cases.',fullMaterialPixelComparison=False))


def prepare():
    job=read(PRIOR/'scene-job.json')
    requests={q['nativeSHA256']:q for q in read(BASE/'camera-job.json')['requests']}
    rows=[json.loads(l) for l in (BASE/'camera-results.jsonl').read_text().splitlines()]
    assert len(rows)==len(ADDED) and {r['native']['reproducedSHA256'] for r in rows}==ADDED
    for r in sorted(rows,key=lambda r:r['native']['reproducedSHA256']):
        h=r['native']['reproducedSHA256'];q=requests[h]
        assert r['native']['matched'] and 'error' not in r and r['recipe']==q['recipe']
        assert all(v['compiled'] and v['compatibleABI'] and sha(Path(v['bytecodeFile']))==v['sha256'] for v in r['variants'])
        assert [v['eye'] for v in r['variants']]==[0,1] and r['recipe']['profile']=='ps_5_0'
        job['programs'].append(dict(original=dict(path=q['nativeBytecodeFile'],sha256=h),
            cameras=[dict(path=v['bytecodeFile'],sha256=v['sha256']) for v in r['variants']],stage=1,
            recipe=hashlib.sha256(json.dumps(r['recipe'],sort_keys=True,separators=(',',':')).encode()).hexdigest(),probeRasterPhase=True))
    job['candidateDefinition']='V198 exact face/hair programs and inactive-input contracts; offscreen water comparison with native headset output'
    write(BASE/'scene-job.json',job)
    for n in ('known-programs.json','capture.request'):shutil.copyfile(PRIOR/n,BASE/n)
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
    trace.census.VERSION = 198; trace.census.ARTIFACT = BASE; trace.census.verify = verify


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
    job = prepare(); coverage(job); source_review()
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
    assert len(job['programs']) == 135 and job['programs'][:133] == old['programs']
    assert {p['original']['sha256'] for p in job['programs'][133:]} == ADDED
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
                assert r['programs'] == 135 and r['createdShaders'] == 405 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
    for device in ('hardware','warp'):
        path = BASE/f'inactive-inputs-{device}.json'; r = read(path); reports.append(path)
        assert r['passed'] and r['debugWarnings'] == 0 and r['actualShaderContracts'] == 5
        assert r['bindingStateRestored'] and r['negativeCases'] == 40
        assert len(r['currentDrawCases']) == 47
        assert {c['program'] for c in r['currentDrawCases']}=={WATER,LIGHTING,SKINNED,HAIR,FACE}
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
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v197-evidence.json', 'character-source-review.json', 'camera-job.json', 'camera-results.jsonl', 'observed-program-coverage.json', 'overlay-manifest.json', 'sampling-negative-controls.json')]
    assets += list((BASE/'shader-review').glob('*.asm'))
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [BASE/'scissor-native-coverage.json'] + [Path(x['trace']) for x in checks]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()] + list((BASE/'camera-bytecode').rglob('*.dxbc'))
    assets += [Path(p['original']['path']) for p in job['programs'][133:]]
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V198 verified: exact face/hair programs and guards; full frame and water image proof still required.')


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
    print('V198 armed; no game launch.')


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
    parser.add_argument('action', choices=('analyze', 'compile', 'prepare', 'tests', 'verify', 'deploy', 'collect', 'restore'))
    globals()[parser.parse_args().action]()
