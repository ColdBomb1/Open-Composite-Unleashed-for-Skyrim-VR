"""V201: retain per-eye water history with observed clears and consecutive-frame ownership."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import struct

import afw_compact_lighting_input_batch as previous
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v201-water-history'
PRIOR = previous.BASE
reflection, trace = previous.reflection, previous.trace
read, write = previous.read, previous.write
CAPTURE = PRIOR/'runtime/61608-2182701859/execution.jsonl'
HAIR = '9baf6d177b3598da8ac05d77c117411b4064054292ae731ceb813377ea6256ce'
FACE = 'b15c0c53aae9c51eaf4b3d991ffa1696122a5df31f697cee70d95ab867cefd67'
ADDED = set()

# This pair only writes unretained target18 in the captured stream.
# Binding the main depth image does not make a draw a depth writer.
EXCLUDED = {
    '1168fdccf1f19f4fa8877ce509d11b47bc1e08b16fb4e666c2c449f3dfb88da3',
    'd373b8d7d3bdc78b9faf42b4f89efb3ac2a17203f7d8c7931a3517b20913be9d',
}
CHANGED = {'AFWCompactDepthStream.h', 'AFWCompactSceneTrial.h', 'AFWCompactPostChainTests.cpp'}
NEW_SOURCES = [INPUT/'src/AFWCompactWaterHistory.h', INPUT/'tests/AFWWaterHistoryFixture.h']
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


BLOCKED = 'f9fa2dc3ac72b562cd0abd0ec5afb70d003527a96973f78e349aebc951e4dcab'


def analyze():
    BASE.mkdir(exist_ok=True)
    report=read(PRIOR/'water-material-report.json');assert len(report['runs'])==1
    frames=report['runs'][0]['frames'];assert len(frames)==2
    results=[]
    for index,f in enumerate(frames):
        d=f['streamReport'];m=d['waterMaterials']
        assert f['complete'] and f['waterBlendSourceComplete'] and not d['failures']
        assert m['draws']==78 and not m['blendConnected'] and all(p['certified'] for p in m['filteredCoverage'])
        for name in ('alphaHistory','exposureHistory'):
            assert d[name]['committed'] and d[name]['bootstrap']==(index==0)
            if index:assert d[name]['ready'] and d[name]['previousFrame']==frames[index-1]['frame']
        results.append(dict(frame=f['frame'],complete=True,waterBlendSourceComplete=True,draws=d['draws'],
            waterDraws=m['draws'],filteredCoverage=m['filteredCoverage'],materialInputAliases=d['materialInputAliases'],
            waterAudit=m['audit'],refraction=[image_summary(x) for x in d['waterInputs']['audit']['refraction']],
            alphaHistory=d['alphaHistory'],exposureHistory=d['exposureHistory'],
            blend=[e for e in d['postEvents'] if e.get('pass')=='water_blend']))
    result=dict(frames=results,capture=str(CAPTURE),captureSHA256=sha(CAPTURE),performanceMeasured=False,
        conclusion='V200 completed both frames with owned water source and retained alpha/exposure history. Water history remains native; V201 connects it with observed clears and strict temporal ownership. Existing right-eye image differences remain; complete execution is not pixel equality.')
    write(BASE/'v200-evidence.json',result);write(PRIOR/'interpretation.json',result)
    capture_observations()


def compile():
    analyze();prepare();source_review()


def water_source_review():
    from prepare_afw_native_ssr import disassemble,instructions
    folder=BASE/'shader-review';folder.mkdir(exist_ok=True)
    h='f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6'
    ch='0ae0585cb2b0787357552a6628298fe12441f52b8c04f9fa48dd7b0f345606db'
    vs='390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30'
    job=prepare();p=next(p for p in job['programs'] if p['original']['sha256']==h)
    vertex=next(p for p in job['programs'] if p['original']['sha256']==vs)
    assert sha(Path(vertex['original']['path']))==vs
    expected=[
        'mul r0.xy, v1.xyxx, cb12[85].xyxx',
        'max r0.xy, r0.xyxx, l(0.000000, 0.000000, 0.000000, 0.000000)',
        'min r1.x, r0.x, cb12[86].z',
        'min r1.y, r0.y, cb12[85].y',
        'sample_indexable(texture2d)(float,float,float,float) r0.x, r1.xyxx, t4.zxyw, s4',
        'lt r0.y, r0.x, l(0.000100)',
        'discard_nz r0.y',
        'sample_indexable(texture2d)(float,float,float,float) r0.yzw, r1.xyxx, t0.wxyz, s0']
    rows=[]
    for eye,q in enumerate(p['cameras']):
        code=Path(q['path']).read_bytes();assert sha(Path(q['path']))==q['sha256']==ch
        assembly=disassemble(code);ops=[l for l in instructions(assembly) if not l.startswith('dcl_')]
        assert ops[:8]==expected
        assert len([l for l in ops if ' t0.' in l])==1 and len([l for l in ops if ' t4.' in l])==1
        path=folder/f'water-blend-eye{eye}.asm';path.write_text(assembly)
        rows.append(dict(eye=eye,shader=q,assembly=str(path),prefix=ops[:8]))
    helper=INPUT/'src/AFWCompactWaterBlendCoverage.h'
    source=helper.read_text();assert all(x in source for x in (h,ch,vs))
    assert 'min(max(uv * frame[85].xy, float2(0,0)), float2(frame[86].z, frame[85].y))' in source
    assert 'm >= 0.0001 && !all(isfinite(color))' in source
    write(BASE/'water-blend-source-review.json',dict(programs=rows,vertexSHA256=vs,helperSHA256=sha(helper),
        condition='mask.Sample(s4, clamp(uv*CB12[85].xy,0,(CB12[86].z,CB12[85].y))).z >= 0.0001',
        sourceRead='source.Sample(s0, same UV).xyz',
        scope='Exact camera program prefix and unique source/mask reads verified. GPU probe uses the same bound quad, CB12 range, samplers and padded raster origin. Certificate only permits this partial source at this consumer; it does not validate image equality, supply temporal history or establish whole-pipeline readiness.'))

def capture_observations():
    states={};slots={};clears=[];blends=[];blocked=[]
    for line in CAPTURE.open():
        r=json.loads(line)
        if r['event']=='state':states[r['id']]=r
        elif r['event']=='native_targets':slots.update({x['resource']:(x['kind'],x['target']) for x in r['slots']})
        elif r['event']=='resource_operation' and r['phase']==3:
            view=r.get('view') or {};target=slots.get(view.get('resource',r.get('destination')))
            if target in ((0,89),(0,90)):clears.append(dict(target=target,operation=r))
        elif r['event']=='command' and r['phase']==3:
            state=states[r['state']];ps=state.get('ps')
            if not ps:continue
            if ps['sha256']=='f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6':
                inp=next(x['view'] for x in ps['bindings'] if x['type']==2 and x['slot']==1);output=state['outputs'][1]
                blends.append(dict(frame=r['frame'],ordinal=r['ordinal'],order=r['order'],inputTarget=slots[inp['resource']],
                    outputTarget=slots[output['resource']],input=inp,output=output))
            if ps['sha256']==BLOCKED:
                t6=next(x['view'] for x in ps['bindings'] if x['type']==2 and x['slot']==6)
                cb=next(x for x in r['constantSamples'] if x['stage']=='ps' and x['slot']==4)
                blocked.append(dict(frame=r['frame'],ordinal=r['ordinal'],order=r['order'],t6Target=slots.get(t6['resource']),
                    descriptor=cb,outputTargets=[slots.get(v['resource']) for v in state['outputs'] if v]))
    assert len(clears)==len(blends)==2
    for blend,clear in zip(blends,clears):
        assert blend['frame']==clear['operation']['frame'] and clear['operation']['order']<blend['order']
        assert clear['target']==blend['outputTarget'] and clear['operation']['values']==[0.0]*4
    assert blends[1]['input']['resource']==blends[0]['output']['resource']
    write(BASE/'water-history-observation.json',dict(clears=clears,blends=blends,
        conclusion='Native history alternates89/90 and clears current output to RGBA zero immediately before blending. A connected implementation must preserve the observed clears, log-encoded premultiplied alpha and allocation identity, and reject discontinuous history. This observation alone is not a validity proof.'))
    write(BASE/'blocked-material-observation.json',blocked)


def guarded_read(ops):
    """Recognize one t6 read immediately dominated by descriptor technique==2.

    DXBC vector components are selected by destination lane, including source
    swizzles. The comparison may write a different predicate register. Anything
    outside this small proof shape is left unqualified, never inferred inactive.
    """
    import re
    calls=[i for i,line in enumerate(ops) if not line.startswith('dcl_') and re.search(r'\bt6\b',line)]
    if len(calls)!=1 or calls[0]<3:return None
    i=calls[0];g=ops[i-3:i+1]
    comparison=re.fullmatch(r'ieq (r[0-9]+\.[xyzw]), (r[0-9]+)\.([xyzw]), l\(2\)',g[1])
    if not comparison:return None
    predicate,source,lane=comparison.groups()
    if g[2]!=f'if_nz {predicate}' or not g[3].startswith('sample_indexable'):return None
    extract=re.fullmatch(r'ubfe (r[0-9]+)\.([xyzw]+), l\(([^)]+)\), l\(([^)]+)\), cb4\[0\]\.([xyzw]+)',g[0])
    if not extract:return None
    destination,mask,widths,offsets,swizzle=extract.groups();k='xyzw'.index(lane)
    def component(text):
        values=text.split(', ')
        return int(values[0],0) if len(values)==1 else int(values[k],0) if len(values)==4 else None
    if destination!=source or lane not in mask or component(widths)!=6 or component(offsets)!=24:return None
    if (swizzle[0] if len(swizzle)==1 else swizzle[k] if len(swizzle)==4 else None)!='y':return None
    return dict(instruction=i,guard=g,predicate=predicate,descriptorRegister='cb4[0].y')


def lighting_review(generate=False):
    from prepare_afw_native_ssr import disassemble,instructions
    job=prepare();qualified=[];excluded=[];negative=0
    folder=BASE/'shader-review';folder.mkdir(exist_ok=True)
    for program in job['programs']:
        if program['stage']!=1:continue
        native=program['original']['sha256'];variants=[]
        for name,code in zip(('native','left','right'),[program['original'],*program['cameras']]):
            path=Path(code['path']);assert sha(path)==code['sha256']
            assembly=disassemble(path.read_bytes());ops=instructions(assembly);proof=guarded_read(ops)
            if proof:
                g=proof['guard'];predicate=proof['predicate']
                controls=[
                    [g[0].replace('cb4[0]','cb3[0]'),*g[1:]],
                    [g[0].replace('cb4[0]','cb4[1]'),*g[1:]],
                    [g[0],g[1].replace('l(2)','l(3)'),*g[2:]],
                    [*g[:2],f'if_z {predicate}',g[3]],
                    [*g[:2],'if_nz r99.x',g[3]],
                    [g[0],g[1].replace('ieq ','ine '),*g[2:]],
                    [*g,g[3]],
                    [g[0],'mov r99.x, l(0)',*g[1:]],
                ]
                # Changed field width/shift and source component independently
                # reject, even for packed vector bitfield instructions.
                import re
                controls.append([re.sub(r'l\(([^)]+)\)',lambda m:'l('+', '.join('5' if x=='6' else x for x in m[1].split(', '))+')',g[0],count=1),*g[1:]])
                controls.append([g[0].replace('24','23'),*g[1:]])
                controls.append([g[0].replace('y','x'),*g[1:]])
                assert all(guarded_read(c) is None for c in controls)
                negative+=len(controls)
            variants.append(dict(variant=name,code=code,proof=proof))
            if native==BLOCKED:
                (folder/f'blocked-{name}.asm').write_text(assembly)
        if all(v['proof'] for v in variants):qualified.append(dict(native=native,variants=variants))
        else:excluded.append(dict(native=native,reason='not a unique directly guarded emissive read in all three executables'))
    assert len(qualified)==29 and BLOCKED in {p['native'] for p in qualified}
    assert {LIGHTING,SKINNED,HAIR,FACE}<={p['native'] for p in qualified}
    header=['#pragma once','#include <array>','','namespace afw_compact_trial {',
        '// Generated by afw_compact_lighting_input_batch.py from exact reviewed',
        '// executable guards. Shader changes require fresh qualification.',
        'struct InactiveInputContract { const char* native; std::array<const char*,2> cameras; };',
        'inline constexpr InactiveInputContract LightingInputContracts[]{']
    for item in qualified:
        a,b=[v['code']['sha256'] for v in item['variants'][1:]]
        header.append('    {"'+item['native']+'",{"'+a+'","'+b+'"}},')
    header.extend(['};','}',''])
    text='\n'.join(header);path=INPUT/'src/AFWCompactLightingInputContracts.h'
    if generate:path.write_text(text)
    else:assert path.read_text()==text,'Reviewed contract table changed'
    result=dict(qualified=qualified,excluded=excluded,negativeControls=negative,
        condition='((PixelShaderDescriptor >> 24) & 63) == 2',descriptorCB=4,descriptorByteOffset=4,
        generatedHeader=str(path),generatedHeaderSHA256=sha(path),
        scope='Unique t6 read and immediately dominating guard checked in native and both compact executables. Runtime still requires current descriptor and rejects active or unavailable input. No global validity promotion or feature removal.')
    write(BASE/'lighting-input-source-review.json',result)


def source_review():
    water_source_review();lighting_review()


def prepare():
    BASE.mkdir(exist_ok=True)
    job=read(PRIOR/'scene-job.json')
    job['candidateDefinition']='V201 owned water temporal history with observed clear, exact allocation identity, and no native reseed after initial bootstrap; offscreen native-headset comparison'
    job['connectedWaterHistory']=True
    write(BASE/'scene-job.json',job)
    for n in ('known-programs.json','capture.request','overlay-manifest.json'):shutil.copyfile(PRIOR/n,BASE/n)
    if not (BASE/'overlay').exists():shutil.copytree(PRIOR/'overlay',BASE/'overlay')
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
    trace.census.VERSION = 201; trace.census.ARTIFACT = BASE; trace.census.verify = verify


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


def history_diagnostics():
    rows=[]
    for device in ('hardware','warp'):
        h=read(BASE/f'post-chain-{device}.json')['waterHistory']
        different=[]
        for case in h['cases']:
            for frame in case['frames']:
                for diff in frame['nativeDifferences']:
                    different.append(dict(device=device,width=case['width'],initialOutput=case['initialOutput'],
                        linear=case['linear'],moving=case['moving'],frame=frame['frame'],**diff))
        rows.append(dict(device=device,cases=len(h['cases']),negativeCases=h['negativeCases'],
            exactTemporalImports=all(f['historyImportExact'] for c in h['cases'] for f in c['frames']),
            staticImagesExact=all(f['exactOutputs']==4 for c in h['cases'] if not c['moving'] for f in c['frames']),
            motionNativeImagesExact=not different,differences=different))
    # The inherited post-chain fixture uses this smaller manifest; confirm its
    # water executables are identical to the newly staged full scene manifest.
    fixture=read(BASE.parent/'v184-hdr-chain/scene-job.json');current=read(BASE/'scene-job.json')
    hashes=('390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30',
        'f3f81d3a33035d38140c304d17e3db542f72e8f87041abc062edc1ae2e2bfeb6')
    for h in hashes:
        a=next(p for p in fixture['programs'] if p['original']['sha256']==h)
        b=next(p for p in current['programs'] if p['original']['sha256']==h)
        assert [c['sha256'] for c in a['cameras']]==[c['sha256'] for c in b['cameras']]
    write(BASE/'water-history-validation.json',dict(devices=rows,testedWaterProgramsMatch=True,
        scope='Temporal ownership and static native equality pass. Motion native-image differences are recorded without being accepted as pixel equality. No shader tolerance was changed or full-frame/performance claim made.'))


def verify():
    job = prepare(); coverage(job); source_review(); history_diagnostics()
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
    assert len(job['programs']) == 135 and job['programs'] == old['programs']
    assert {k:v for k,v in job.items() if k not in ('programs','candidateDefinition','connectedWaterHistory')} == {k:v for k,v in old.items() if k not in ('programs','candidateDefinition','connectedWaterHistory')}
    assert job['connectedWaterHistory']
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
                fc=r['filteredCoverage'];assert fc['passed'] and len(fc['cases'])==32 and fc['negativeCases']==28
                assert fc['nativeStateRestored'] and fc['nativeColorUnchanged']
            if prefix == 'bloom-chain':
                assert len(r['cases'])==8 and r['exposureHistoryCases']==8 and r['negativeCases']>=242
                assert all(r[k] for k in ('nativeIntermediatePoisoned','independentNativeOracle','tonemapUsesOwnedExposure','connectedBloomTested','tonemapUsesOwnedBloom','ownedBloomPositiveControl'))
                assert {(c['eyeWidth'],c['dynamic'],c['sourceTarget']) for c in r['cases']} == {(w,d,t) for w in (2045,3647) for d in (0,1) for t in (1,2)}
                assert all(len(c['toneOracle'])==2 and all(e['available'] and e['maxByteDifference']<=1 for e in c['toneOracle']) for c in r['cases'])
            if prefix == 'post-chain':
                h=r['waterHistory']; assert h['passed'] and len(h['cases'])==16 and h['negativeCases']==192
                assert all(h[k] for k in ('nativeHistoryPoisoned','independentPackedOracle','nativeTargetsUnchanged','bindingsRestored','nativePoisonPositiveControl','nonzeroMotion'))
                for case in h['cases']:
                    assert len(case['frames'])==3
                    for index,frame in enumerate(case['frames']):
                        assert frame['historyImportExact'] and frame['history']['committed'] and frame['history']['bootstrap']==(index==0)
                        if not case['moving']:assert frame['exactOutputs']==4 and not frame['nativeDifferences']
            if prefix == 'manifest':
                assert r['programs'] == 135 and r['createdShaders'] == 405 and r['productionCaptureInitialized']
                assert r['manifestSHA256'] == sha(BASE/'scene-job.json')
    for device in ('hardware','warp'):
        path = BASE/f'inactive-inputs-{device}.json'; r = read(path); reports.append(path)
        assert r['passed'] and r['debugWarnings'] == 0 and r['actualShaderContracts'] == 30
        assert r['bindingStateRestored'] and r['negativeCases'] == 352 and r['unqualifiedShaders'] == 49
        assert len(r['currentDrawCases']) == 272
        assert {c['program'] for c in r['currentDrawCases']}=={WATER}|{p['native'] for p in read(BASE/'lighting-input-source-review.json')['qualified']}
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
    assets = reports + [BASE/n for n in ('scene-job.json', 'known-programs.json', 'capture.request', 'tested-binaries.json', 'v200-evidence.json', 'water-history-validation.json', 'water-blend-source-review.json', 'lighting-input-source-review.json', 'water-history-observation.json', 'blocked-material-observation.json', 'observed-program-coverage.json', 'overlay-manifest.json', 'sampling-negative-controls.json')]
    assets += list((BASE/'shader-review').glob('*.asm'))
    assets += list((BASE/'negative-controls').rglob('*.hlsli'))
    assets += [BASE/'scissor-native-coverage.json'] + [Path(x['trace']) for x in checks]
    assets += [p for p in (BASE/'overlay').rglob('*') if p.is_file()]
    write(BASE/'verification.json', dict(passed=True, sourceFiles=files,
        assets=[dict(path=str(p), sha256=sha(p)) for p in sorted(set(assets))], reusedAssets=list(inherited.values()),
        baseline=prior['baseline'], installedSourcesUnchanged=len(installed), freshValidationReports=len(reports),
        candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'), jobSHA256=sha(BASE/'scene-job.json'),
        wholePipelineReady=False, performanceMeasured=False))
    print('V201 verified: owned water temporal routing; complete in-game history and image correctness require capture.')


def deploy():
    configure(); trace.census.deploy(); r = read(BASE/'deployment.json')
    r['created'].append(str(trace.mixed.MARKER))
    r.update(offscreenCompactScene=True, captureTrigger=trace.settled.TRIGGER,
        connectedColorTargets=trace.TARGETS, connectedColorFrameLimit=2, connectedReflections=True,
        connectedAlphaHistory=True, connectedExposureHistory=True, probeWaterInputs=True,
        probeWaterMaterials=True, qualifiedWaterBlendSource=True, connectedWaterHistory=True, nativeWaterHistory=False, connectedFrame=False, performanceMeasured=False)
    write(BASE/'deployment.json', r); shutil.copyfile(BASE/'scene-job.json', trace.mixed.MARKER)
    shutil.copyfile(BASE/'capture.request', GAME/'NativePipelineCapture.request')
    shutil.copyfile(INPUT/'build/vs/Release/OpenCompositeInput.dll', BASE/'tested-OpenCompositeInput.dll')
    assert sha(trace.mixed.MARKER) == sha(BASE/'scene-job.json')
    print('V201 armed; no game launch.')


def collect():
    legacy.BASE = BASE
    legacy.configure = configure
    legacy.collect()
    report=read(BASE/'water-material-report.json')
    for run in report['runs']:
        for frame in run['frames']:
            d=frame['streamReport'];m=d['waterMaterials']
            proof=m.get('filteredCoverage',[])
            blends=[e for e in d['postEvents'] if e.get('pass')=='water_blend']
            owned=bool(blends) and all(
                any(i.get('target')==88 and i.get('domain')=='filtered_partial_water' for i in e.get('connectedInputs',[])) and
                not any(i.get('target')==88 for i in e.get('nativeSeedInputs',[])) for e in blends)
            frame['waterBlendSourceComplete']=bool(m.get('blendSourceConnected') and len(proof)==2 and
                all(p.get('certified') for p in proof) and {p['eye'] for p in proof}=={0,1} and owned)
            history=d.get('waterHistory') or {}
            inputDomain='initial_native_water_bootstrap' if history.get('bootstrap') else 'previous_compact_water'
            frame['waterHistoryComplete']=bool(history.get('committed') and history.get('produced') and history.get('loaded') and not history.get('failed') and
                all(any(i.get('slot')==1 and i.get('domain')==inputDomain for i in e.get('connectedInputs',[])+e.get('nativeSeedInputs',[])) for e in blends))
            frame['complete']=bool(frame['complete'] and frame['waterBlendSourceComplete'] and frame['waterHistoryComplete'])
    write(BASE/'water-material-report.json',report)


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
