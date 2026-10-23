"""V159: extend compact depth through mixed G-buffer writers; sample visible draws.

Bounded representative draws in both cameras; no timings or connected-frame
claims. Reuses immutable camera assets and receipt-backed deployment/restore.
"""
import argparse
from collections import defaultdict
from datetime import datetime
import hashlib
import json
from pathlib import Path
import shutil

import afw_native_execution as census
from verify_afw_compact_boundaries import ROOT, INPUT, GAME, baseline, installed_sources, sha

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v159-mixed-depth'
ART = BASE.parent
MARKER = GAME/'CompactSceneProbe.request'
CAPTURE = ART/'v158-connected-depth/runtime/9980-1790688171/execution.jsonl'


def read(path):
    return json.loads(Path(path).read_text())


def prepare():
    BASE.mkdir(exist_ok=True)
    rows = [json.loads(s) for s in CAPTURE.read_text().splitlines()]
    assert rows[-1]['reason'] == 'complete' and not rows[-1]['failed']
    states = {r['id']:r for r in rows if r['event'] == 'state'}
    resources = {r['id']:r for r in rows if r['event'] == 'resource'}
    slots = next(r['slots'] for r in rows if r['event'] == 'native_targets')
    by_key = {(s['kind'], s['target']):s['resource'] for s in slots}
    root = resources[by_key[0,1]]
    owned = read(ART/'v147-owned-pipeline/owned-targets.json')['rules']
    rules = [dict(kind=r['kind'],target=r['target'],format=resources[by_key[r['kind'],r['target']]]['format'])
             for r in owned if r['storage'] == 1
             and resources[by_key[r['kind'],r['target']]]['width'] == root['width']
             and resources[by_key[r['kind'],r['target']]]['height'] == root['height']
             and resources[by_key[r['kind'],r['target']]]['mips'] == 1]
    admitted = {by_key[r['kind'],r['target']] for r in rules}
    bank = read(ART/'v145-pipeline-domain/pipeline-job.json')
    programs = {p['nativeSHA256']:p for p in bank['programs']}
    # Stratify by material family AND depth/color output; this avoids spending
    # the whole batch on hundreds of instances of the first distant-tree pass.
    groups = defaultdict(dict)
    for c in rows:
        if c['event'] != 'command' or c['kind'] not in (2,3) or c.get('instances',0)<2 or c['instances']%2:
            continue
        s = states[c['state']]
        v,p = ((s.get(stage) or {}).get('sha256') for stage in ('vs','ps'))
        outputs = [o['resource'] for o in s['outputs'] if o]
        if s.get('depth'):
            outputs.append(s['depth']['resource'])
        if not outputs or not set(outputs)<=admitted or v not in programs or p not in programs:
            continue
        if any(s.get(stage) for stage in ('gs','hs','ds')):
            continue
        family = programs[v]['recipe']['path'] + ('/color' if any(s['outputs']) else '/depth')
        groups[family][v,p] = groups[family].get((v,p),0)+1
    selected = []
    # Three material permutations, plus an exact utility control. Pair the old
    # isolated seed with connected compact depth in the SAME native draw.
    for family in ('Lighting.hlsl/color','Utility.hlsl/color'):
        pairs=groups[family]
        for v,p in sorted(pairs,key=pairs.get,reverse=True)[:3 if family.startswith('Lighting') else 1]:
            selected.append(dict(family=family,vs=v,ps=p,nativeDrawOccurrences=pairs[v,p]))
    assert len(selected)==4
    # V158's first unsupported writer. Keep this explicit case in the batch
    # so the boundary extension is measured, not merely inferred from counts.
    terrain=('19182544fbdb3c90b9f243a4165dade4004707aed585cbfab23351d56ce0b515',
             '90d970ee5f5562678890e3853ff0127882c8f3b0a8a6136fe0d57472b02206df')
    assert terrain in groups['Lighting.hlsl/color']
    if not any((x['vs'],x['ps'])==terrain for x in selected):
        selected.append(dict(family='Lighting.hlsl/terrain-depth',vs=terrain[0],ps=terrain[1],
                             nativeDrawOccurrences=groups['Lighting.hlsl/color'][terrain]))
    frame_count=sum(rows[-1]['phaseFrames'])
    for case in selected:
        case['sampleStride']=max(1,case['nativeDrawOccurrences']//frame_count//8)
    # Include all observed main-depth-bound programs, including mixed MRT
    # writers. Runtime checks actual depth/stencil writes and public ownership.
    main_depth=by_key[1,0]
    depth_programs=set();depth_pairs=set();depth_draws=0
    for c in rows:
        if c['event']!='command':continue
        state=states[c['state']]
        if (state.get('depth') or {}).get('resource')!=main_depth:continue
        pair=tuple((state.get(stage) or {}).get('sha256') for stage in ('vs','ps'))
        assert pair[0] in programs and (pair[1] is None or pair[1] in programs)
        depth_programs.update(h for h in pair if h);depth_pairs.add(pair);depth_draws+=1
    # Hash exactly the effective sorted tree used by the C++ shader bank.
    import struct
    tree = {}
    for folder in (bank['nativeSource'],bank['overlaySource']):
        for p in Path(folder).rglob('*'):
            if p.is_file() and p.suffix in ('.hlsl','.hlsli'):
                tree[p.relative_to(folder).as_posix()] = p
    b = b''
    for name,p in sorted(tree.items()):
        text = name.encode();b += struct.pack('<I',len(text))+text+bytes.fromhex(sha(p))
    source_hash = hashlib.sha256(b).hexdigest()
    required = {x[stage] for x in selected for stage in ('vs','ps')} | depth_programs
    result = []
    for code in sorted(required):
        p = programs[code]
        original = Path(p['nativeBytecodeFile']);assert sha(original)==code
        cameras = []
        for v in p['variants']:
            path = Path(v['bytecodeFile']);assert sha(path)==v['sha256']
            cameras.append(dict(path=str(path),sha256=v['sha256']))
        recipe = json.dumps(p['recipe'],sort_keys=True,separators=(',',':')).encode()
        result.append(dict(original=dict(path=str(original),sha256=code),cameras=cameras,
                           stage=p['stage'],recipe=hashlib.sha256(recipe).hexdigest()))
    job = dict(schema=1,width=root['width'],height=root['height'],rules=rules,cases=selected,programs=result,
               sourceTree=source_hash,compiler=bank['compilerSHA256'],capture=str(CAPTURE),captureSHA256=sha(CAPTURE),
               connectedDepth=True,minimumRasterSamples=1024,depthPrograms=len(depth_programs),depthPairs=len(depth_pairs),capturedDepthDraws=depth_draws,
               connectedFrame=False,performanceMeasured=False)
    census.write(BASE/'scene-job.json',job)
    print(json.dumps(dict(cases=len(selected),programs=len(result),families=[x['family'] for x in selected],nativeExtent=[root['width'],root['height']])))
    return job


def verify():
    job = prepare()
    original = baseline();sources=installed_sources()
    assert sha(GAME/'Data/SKSE/Plugins/CommunityShaders.dll')==census.ORIGINAL_CS
    # Existing components stay immutable except the audited eight-MRT
    # FL11_0 binding fix, covered by scene and resource-map regressions.
    previous=read(ART/'v151-cache-boundaries/verification.json')
    for x in previous['sourceFiles']:
        assert sha(Path(x['snapshot']))==x['sha256']
        if Path(x['path']).name not in ('CMakeLists.txt','AFWCompactBindingScope.h'):assert sha(Path(x['path']))==x['sha256']
    for device in ('hardware','warp'):
        r=read(BASE/f'scene-{device}.json')
        assert r['passed'] and r['eyes']==2 and r['outputs']==2 and r['debugWarnings']==0
        assert r['nativeImagesUnchanged'] and r['manifestOwnerTested'] and r['depthFormat']=='D24S8'
        assert r['comparisonAttributionTested'] and r['oneAttemptPerFrameTested'] and r['connectedDepthStreamTested'] and r['mixedDepthStreamTested'] and r['visibilitySamplingTested']
        chain=read(BASE/f'depth-chain-{device}.json')
        assert chain['passed'] and chain['debugWarnings']==0 and chain['mixedGridMismatches']>0
        assert all(x['connected']['available'] and x['connected']['changedPixels']==0 for x in chain['reports'])
        resource_map=read(BASE/f'resource-map-{device}.json')
        assert resource_map['passed'] and resource_map['debugWarnings']==0
        r32=read(BASE/f'scene-r32-{device}.json')
        assert r32['passed'] and r32['debugWarnings']==0 and r32['depthFormat']=='D32'
        assert r32['nativeImagesUnchanged'] and r32['manifestOwnerTested'] and r32['mixedDepthStreamTested'] and r32['visibilitySamplingTested']
        assert r['nativeInstances']==4 and r['compactInstances']==2 and r['preservedStartInstance']==3 and r['negativeChecks']>=4
        for eye in r['comparisons']:
            assert all(x['available'] and x['changedBytes']==0 for x in eye['images'])
            assert eye['images'][0]['nativeDrawWork']['changedPixels']>0
        passive=read(BASE/f'passive-{device}.json')
        assert passive['passed'] and passive['pixelsUnchanged']==663 and passive['debugWarnings']==0
    snapshot=BASE/'source-snapshots';snapshot.mkdir(exist_ok=True)
    files=[INPUT/'src'/n for n in ('AFWCompactSceneTrial.h','AFWCompactDrawVisibility.h','AFWCompactDepthStream.h','AFWCompactSceneInputs.h','AFWCompactSceneComparison.h','AFWNativeResourceObserver.h','AFWNativeExecutionCapture.h','AFWEngineEye.h','AFWCompactRasterPass.h','AFWCompactSharedDimensions.h',
        'AFWCompactSceneDraw.h','AFWCompactStereoInstances.h','AFWCompactResourceMap.h','AFWCompactBindingScope.h','AFWCompactShaderBank.h','AFWImageComparison.h')]
    files += [Path(__file__),INPUT/'tests/AFWCompactSceneTrialTests.cpp',INPUT/'tests/AFWCompactDepthChainTests.cpp',INPUT/'tests/AFWCompactResourceMapTests.cpp',INPUT/'CMakeLists.txt']
    receipts=[]
    for p in files:
        dst=snapshot/p.name;shutil.copyfile(p,dst);receipts.append(dict(path=str(p),sha256=sha(p),snapshot=str(dst)))
    census.write(BASE/'known-programs.json',census.known_programs())
    census.write(BASE/'verification.json',dict(passed=True,verified=datetime.now().isoformat(),baseline=original['files'],
        sourceFiles=receipts,installedSourcesUnchanged=len(sources),candidateInputSHA256=sha(INPUT/'build/vs/Release/OpenCompositeInput.dll'),
        assets=[dict(path=str(p),sha256=sha(p)) for p in [BASE/'scene-job.json',*[BASE/f'{prefix}-{device}.json' for prefix in ('scene','scene-r32','passive','depth-chain','resource-map') for device in ('hardware','warp')]]],
        jobSHA256=sha(BASE/'scene-job.json'),cases=len(job['cases']),wholePipelineReady=False,performanceMeasured=False))


def configure():
    census.VERSION=159;census.ARTIFACT=BASE;census.verify=verify


def deploy():
    configure();census.deploy()
    path=BASE/'deployment.json';r=read(path);r['created'].append(str(MARKER))
    r.update(offscreenCompactScene=True,connectedFrame=False,performanceMeasured=False);census.write(path,r)
    shutil.copyfile(BASE/'scene-job.json',MARKER)
    assert sha(MARKER)==sha(BASE/'scene-job.json')
    print('V159 mixed-writer compact depth batch armed. No game launch.')


def collect():
    configure();census.collect()
    results=[]
    for file in (BASE/'runtime').glob('*/compact-scene.jsonl'):
        rows=[json.loads(x) for x in file.read_text().splitlines()]
        for row in rows:
            if row['event']=='comparison':
                results.append(dict(family=row['family'],frame=row['frame'],phase=row['phase'],bothEyesExercised=row.get('bothEyesExercised',False),
                    rasterCoverage=row.get('rasterCoverage'),connectedRasterCoverage=row.get('connectedRasterCoverage'),belowSampleThreshold=row.get('belowSampleThreshold'),nativeInstances=row['nativeInstances'],compactInstances=row['compactInstances'],pipeline=row.get('pipeline'),depthStream=row.get('depthStream'),connectedFailure=row.get('connectedFailure'),connectedResults=row.get('connectedResults'),
                    eyes=[dict(eye=e['eye'],available=all(i['available'] for i in e['images']),
                        changedPixels=[i.get('changedPixels') for i in e['images']],
                        nativeDrawPixels=e['images'][0]['nativeDrawWork'].get('changedPixels'),
                        attribution=e['images'][0].get('drawAttribution'),
                        numeric=[dict(depth=i.get('depthDifference'),hdr=i.get('linearHDRDifference')) for i in e['images']]) for e in row['results']]))
        print(json.dumps(dict(path=str(file),rejected=[{k:x[k] for k in ('family','frame','reason')} for x in rows if x['event']=='rejected'],frames=[x for x in rows if x['event'] in ('frame_end','depth_stream_end','depth_stream_begin_failed')]),indent=2))
    census.write(BASE/'scene-report.json',dict(comparisons=results,connectedFrame=False,performanceMeasured=False))
    print(json.dumps(results,indent=2))


def restore():
    configure();census.restore()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('action',choices=('prepare','verify','deploy','collect','restore'))
    globals()[parser.parse_args().action]()
