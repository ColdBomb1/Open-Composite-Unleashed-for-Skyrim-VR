"""Qualify exact V143 world uploads against the prepared scene-draw adapter.

The census stopped during an open menu frame. Only fully closed world frames
are used, and synthetic vertices/textures still do not qualify scene pixels.
Keep the older V142 proof and its four-frame inputs unchanged.
"""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct

from afw_execution_records import command_state
from prepare_afw_world_camera_replay import BASE as CAMERAS, REPLAY
from verify_afw_compact_boundaries import ROOT, sha

BASE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v144-observed-scene-constants'
CAPTURE = ROOT / 'OpenCompositeSkyrimVR/tests/artifacts/v143-native-execution/runtime/93412-1707103562/execution.jsonl'


def qualify():
    rows = [json.loads(line) for line in CAPTURE.read_text(encoding='utf-8').splitlines()]
    assert rows[0]['schema'] == 6
    summary = rows[-1]
    assert summary['event'] == 'summary' and summary['failed'] and summary['reason'] == 'state_capacity'
    for name in ('layoutMissing', 'geometryMissing', 'namedGlobalMissing', 'instanceParameterMissing',
                 'cpuConstantMissing', 'cpuShadowEvictions', 'unknownBoundStages', 'unavailableBoundMetadata'):
        assert summary[name] == 0, name
    collection = json.loads((CAPTURE.parent.parent.parent / 'execution-report.json').read_text(encoding='utf-8'))
    run, = collection['runs']
    assert Path(run['path']) == CAPTURE.parent and run['summary'] == summary
    assert not run['parseErrors'] and not run['binaryErrors'] and not run['sampledPhasesComplete']
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    begins = {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_begin'}
    ends = {(r['phase'], r['frame']): r for r in rows if r['event'] == 'frame_end'}
    commands = [r for r in rows if r['event'] == 'command']
    command_counts = Counter((r['phase'], r['frame']) for r in commands)
    operation_counts = Counter((r['phase'], r['frame']) for r in rows if r['event'] == 'resource_operation')
    for key, end in ends.items():
        assert key in begins and end['commands'] == command_counts[key]
        assert end['resourceOperations'] == operation_counts[key]
    closed = {k for k in ends if k[0] == 3}
    assert len(closed) == 6
    job = json.loads((CAMERAS / 'camera-job.json').read_text(encoding='utf-8'))
    requests = {r['nativeSHA256']: r for r in job['requests']}
    results = {r['native']['nativeSHA256']: r for r in
               (json.loads(line) for line in (CAMERAS / 'camera-results.jsonl').read_text(encoding='utf-8').splitlines())}
    payloads, source_proof = {}, {}
    observed_content = defaultdict(set)
    upload_counts, null_counts, counts, families = Counter(), Counter(), Counter(), Counter()
    cases, bone_pairs = {}, 0

    def content(binding, name):
        value = binding.get('cpuContents', {})
        if not value.get('available'):
            return None
        digest = value['sha256']
        file = CAPTURE.parent / 'cpu-constants' / (digest + '.bin')
        if digest not in payloads:
            data = file.read_bytes()
            assert hashlib.sha256(data).hexdigest() == digest and len(data) == value['bytes']
            assert len(data) == resources[binding['resource']]['bytes']
            payloads[digest] = data
        assert binding['firstConstant'] == 0 and binding['constantCount'] == 4096
        assert value['provenance']['write'] > 0 and not value['gpuReadback'] and not value['namedLayoutInferred']
        observed_content[name].add(digest)
        upload_counts[name] += 1
        return payloads[digest], dict(file=str(file), sha256=digest, bytes=value['bytes'], name=name,
                                    slot=binding['slot'], firstConstant=binding['firstConstant'],
                                    constantCount=binding['constantCount'], provenance=value['provenance'])

    for command in commands:
        if (command['phase'], command['frame']) not in closed:
            continue
        state = command_state(states, command)
        code = (state.get('vs') or {}).get('sha256')
        if state['kind'] != 'raster' or not code:
            continue
        shader = shaders[code]
        declarations = {b['name']: b for b in shader['bindings'] if b['type'] == 0}
        vr = declarations.get('VRValues')
        if not vr:
            continue
        binding = next(b for b in state['vs']['bindings'] if b['slot'] == vr['slot'] and b['type'] == 0)
        observed = content(binding, 'VRValues')
        assert observed is not None
        flag = next(f for cb in shader['constantBuffers'] if cb['name'] == 'VRValues'
                    for f in cb['fields'] if f['name'] == 'StereoEnabled')
        if struct.unpack_from('<f', observed[0], flag['offset'])[0] != 1:
            continue
        assert code in requests and all(not state.get(s) for s in ('gs', 'hs', 'ds'))
        assert command['kind'] in (2, 3) and command['instances'] >= 2 and command['instances'] % 2 == 0
        ia = state['inputAssembler']
        assert ia['layoutBound'] and ia['layoutAvailable'] and ia['elements']
        assert all(e['step'] == 0 if e['classification'] == 0 else e['step'] % 2 == 0 for e in ia['elements'])
        by_slot = {}
        for e in ia['elements']:
            identity = (e['classification'], e['step'])
            assert e['slot'] not in by_slot or by_slot[e['slot']] == identity
            by_slot[e['slot']] = identity
        assert set(by_slot) <= {b['slot'] for b in ia['vertexBuffers']}
        request, result = requests[code], results[code]
        assert result['native']['matched'] and result['native']['reproducedSHA256'] == code
        assert request['recipe'] == result['recipe'] and all(v['compatibleABI'] for v in result['variants'])
        path = request['recipe']['path']
        if path not in source_proof:
            source = REPLAY / 'camera-sources/native' / path
            assert sha(source) == job['sources'][path]
            text = re.sub(r'/\*.*?\*/|//[^\n]*', '', source.read_text(encoding='utf-8'), flags=re.S)
            reads = len(re.findall(r'\binput\.InstanceID\b', text))
            camera_reads = len(re.findall(
                r'Stereo::GetEyeIndexVS\(\s*#\s*(?:ifdef\s+VR|if\s+defined\s*\(\s*VR\s*\))'
                r'\s+input\.InstanceID\s+#\s*endif\s*\)', text))
            assert reads == camera_reads and reads > 0
            source_proof[path] = dict(path=str(source), sha256=sha(source), instanceIDReads=reads,
                                      allReadsSelectCamera=True, exactNativeRecipesReproduced=True)
        counts[code] += 1
        families[path] += 1
        uploads = []
        for b in state['vs']['bindings']:
            if b.get('type') != 0:
                continue
            name = next(n for n, d in declarations.items() if d['slot'] == b['slot'])
            actual = content(b, name)
            native_null = b['resource'] == 0 and b['cpuContents'].get('reason') == 'null_constant_binding'
            if name in ('PerGeometry', 'PerTechnique', 'PerMaterial', 'BonesBuffer', 'PreviousBonesBuffer') and not native_null:
                assert actual is not None, (code, name, command['order'])
            if actual:
                uploads.append(dict(actual[1], bound=True))
            elif native_null:
                null_counts[name] += 1
                uploads.append(dict(name=name, slot=b['slot'], bound=False,
                                    firstConstant=b['firstConstant'], constantCount=b['constantCount']))
        names = {u['name']: u for u in uploads}
        if 'BonesBuffer' in names and 'PreviousBonesBuffer' in names:
            bone_pairs += names['BonesBuffer']['sha256'] != names['PreviousBonesBuffer']['sha256']
        # Exercise one exact draw per shader/layout in every captured world
        # frame, including distinct animation uploads; retain its witness order.
        layout_key = hashlib.sha256(json.dumps(ia['elements'], sort_keys=True).encode()).hexdigest()
        key = (code, layout_key, command['frame'])
        if key not in cases:
            cases[key] = dict(nativeSHA256=code, nativeBytecodeFile=request['nativeBytecodeFile'],
                recipe=request['recipe'], variants=result['variants'], elements=ia['elements'],
                vertexBindings=[dict(slot=b['slot'], stride=b['stride'], offset=b['offset']) for b in ia['vertexBuffers']],
                indexBinding=dict(format=ia['indexBuffer']['format'], offset=ia['indexBuffer']['offset']),
                firstInstance=command['firstInstance'], topology=state['topology'], uploads=uploads,
                observedInstances=Counter(), exampleFrame=command['frame'], exampleOrder=command['order'])
        cases[key]['observedInstances'][command['instances']] += 1
    return dict(passed=True, capture=str(CAPTURE), captureSHA256=sha(CAPTURE), sourceSummary=summary,
        cameraJobFile=str(CAMERAS / 'camera-job.json'), fullCaptureComplete=False,
        closedWorldFrames=sorted(f for _, f in closed), closedCommands=sum(command_counts[k] for k in ends),
        excludedOpenFrameCommands=sum(v for k, v in command_counts.items() if k not in ends),
        stereoDraws=sum(counts.values()), stereoPrograms=len(counts), layoutProgramPairs=len(cases),
        distinctShaderLayoutPairs=len({(c['nativeSHA256'], json.dumps(c['elements'], sort_keys=True)) for c in cases.values()}),
        inputLayouts=len({json.dumps(c['elements'], sort_keys=True) for c in cases.values()}),
        perFamilyDraws=dict(families), sourceProof=list(source_proof.values()),
        absentPreviouslyObservedPrograms=sorted(set(requests) - set(counts)), payloadsVerified=len(payloads),
        observedUploadCounts=dict(upload_counts), nativeNullConstants=dict(null_counts),
        distinctObservedUploads={k: len(v) for k, v in observed_content.items()},
        currentPreviousBonePairsDiffer=bone_pairs, cases=list(cases.values()), liveContentQualified=False,
        menuQualified=False, wholePipelineReady=False, performanceMeasured=False)


if __name__ == '__main__':
    BASE.mkdir(exist_ok=True)
    report = qualify()
    (BASE / 'observed-instances.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k: report[k] for k in ('passed', 'closedWorldFrames', 'stereoDraws', 'stereoPrograms',
          'layoutProgramPairs', 'distinctShaderLayoutPairs', 'payloadsVerified', 'distinctObservedUploads',
          'currentPreviousBonePairsDiffer', 'excludedOpenFrameCommands')}))
