"""Recover original IA/camera evidence from closed V141 world frames only.

A failed census stays failed. This narrower report excludes its open frame and
never grants menu, complete-capture, live-rendering or performance readiness.
"""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct
from verify_afw_compact_boundaries import ROOT, sha
from prepare_afw_world_camera_replay import BASE as CAMERAS, REPLAY

BASE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v142-observed-instances'
CAPTURE = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v141-native-execution/runtime/71152-1702844640/execution.jsonl'


def qualify():
    rows = [json.loads(line) for line in CAPTURE.read_text(encoding='utf-8').splitlines()]
    summary = rows[-1]
    assert summary['event'] == 'summary' and summary['failed'] and summary['reason'] == 'state_capacity'
    assert summary['layoutMissing'] == summary['geometryMissing'] == summary['namedGlobalMissing'] == 0
    assert summary['unknownBoundStages'] == summary['unavailableBoundMetadata'] == 0
    starts = [r for r in rows if r['event'] == 'hook_health' and r.get('startingObservation')]
    assert len(starts) == 1 and starts[0]['contextAttached'] and starts[0]['computeObserverActive'] and starts[0]['boundaryObserverActive']
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    begins = {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_begin'}
    ends = {(r['phase'], r['frame']): r for r in rows if r['event'] == 'frame_end'}
    commands = [r for r in rows if r['event'] == 'command']
    operations = [r for r in rows if r['event'] == 'resource_operation']
    for key, end in ends.items():
        assert key in begins
        assert end['commands'] == sum((r['phase'], r['frame']) == key for r in commands)
        assert end['resourceOperations'] == sum((r['phase'], r['frame']) == key for r in operations)
    closed = {k for k in ends if k[0] == 3}
    assert len(closed) == 4
    camera_job = json.loads((CAMERAS/'camera-job.json').read_text(encoding='utf-8'))
    camera_results = {r['native']['nativeSHA256']: r for r in
        (json.loads(line) for line in (CAMERAS/'camera-results.jsonl').read_text(encoding='utf-8').splitlines())}
    requests = {r['nativeSHA256']: r for r in camera_job['requests']}
    assert len(requests) == len(camera_results) == 46
    payloads = {}

    def content(binding):
        value = binding.get('cpuContents', {})
        if not value.get('available'):
            return None
        digest = value['sha256']
        file = CAPTURE.parent/'cpu-constants'/(digest+'.bin')
        if digest not in payloads:
            data = file.read_bytes()
            assert hashlib.sha256(data).hexdigest() == digest and len(data) == value['bytes']
            assert len(data) == resources[binding['resource']]['bytes']
            payloads[digest] = data
        return payloads[digest], dict(file=str(file), sha256=digest, bytes=value['bytes'],
            slot=binding['slot'], firstConstant=binding['firstConstant'], constantCount=binding['constantCount'])

    source_proof = {}
    cases, counts, families = {}, Counter(), Counter()
    for command in commands:
        if (command['phase'], command['frame']) not in closed:
            continue
        state = states[command['state']]
        if state['kind'] != 'raster':
            continue
        code = (state.get('vs') or {}).get('sha256')
        if not code:
            continue
        shader = shaders[code]
        declarations = {b['name']: b for b in shader['bindings'] if b['type'] == 0}
        vr = declarations.get('VRValues')
        if not vr:
            continue
        binding = next(b for b in state['vs']['bindings'] if b['slot'] == vr['slot'] and b['type'] == 0)
        data, _ = content(binding)
        flag = next(f for cb in shader['constantBuffers'] if cb['name'] == 'VRValues' for f in cb['fields'] if f['name'] == 'StereoEnabled')
        stereo = struct.unpack_from('<f', data, binding['firstConstant']*16+flag['offset'])[0]
        if stereo != 1:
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
        request, result = requests[code], camera_results[code]
        assert result['native']['matched'] and result['native']['reproducedSHA256'] == code
        assert request['recipe'] == result['recipe'] and not result['liveReady'] and all(v['compatibleABI'] for v in result['variants'])
        source = REPLAY/'camera-sources/native'/request['recipe']['path']
        path = request['recipe']['path']
        if path not in source_proof:
            assert sha(source) == camera_job['sources'][path]
            text = source.read_text(encoding='utf-8')
            text = re.sub(r'/\*.*?\*/|//[^\n]*', '', text, flags=re.S)
            reads = len(re.findall(r'\binput\.InstanceID\b', text))
            camera_reads = len(re.findall(
                r'Stereo::GetEyeIndexVS\(\s*#\s*(?:ifdef\s+VR|if\s+defined\s*\(\s*VR\s*\))'
                r'\s+input\.InstanceID\s+#\s*endif\s*\)', text))
            assert reads == camera_reads and reads > 0
            source_proof[path] = dict(path=str(source), sha256=sha(source), instanceIDReads=reads,
                                      allReadsSelectCamera=True, exactNativeRecipesReproduced=True)
        counts[code] += 1
        families[path] += 1
        key = code+':'+hashlib.sha256(json.dumps(ia['elements'], sort_keys=True).encode()).hexdigest()
        if key not in cases:
            uploads = []
            for b in state['vs']['bindings']:
                if b.get('type') != 0:
                    continue
                observed = content(b)
                if observed:
                    _, item = observed
                    item['name'] = next(n for n, d in declarations.items() if d['slot'] == b['slot'])
                    uploads.append(item)
            cases[key] = dict(nativeSHA256=code, nativeBytecodeFile=request['nativeBytecodeFile'],
                recipe=request['recipe'], variants=result['variants'], elements=ia['elements'],
                vertexBindings=[dict(slot=b['slot'], stride=b['stride'], offset=b['offset']) for b in ia['vertexBuffers']],
                indexBinding=dict(format=ia['indexBuffer']['format'], offset=ia['indexBuffer']['offset']),
                firstInstance=command['firstInstance'], topology=state['topology'],
                uploads=uploads, observedInstances=Counter(), exampleFrame=command['frame'], exampleOrder=command['order'])
        cases[key]['observedInstances'][command['instances']] += 1
    return dict(passed=True, capture=str(CAPTURE), captureSHA256=sha(CAPTURE), sourceSummary=summary,
        cameraJobFile=str(CAMERAS/'camera-job.json'),
        fullCaptureComplete=False, closedWorldFrames=sorted(f for _, f in closed),
        closedCommands=sum((r['phase'], r['frame']) in ends for r in commands),
        excludedOpenFrameCommands=sum((r['phase'], r['frame']) not in ends for r in commands),
        stereoDraws=sum(counts.values()), stereoPrograms=len(counts), layoutProgramPairs=len(cases),
        inputLayouts=len({json.dumps(c['elements'], sort_keys=True) for c in cases.values()}),
        perFamilyDraws=dict(families), sourceProof=list(source_proof.values()),
        absentPreviouslyObservedPrograms=sorted(set(requests)-set(counts)), payloadsVerified=len(payloads),
        cases=list(cases.values()), liveContentQualified=False, menuQualified=False,
        wholePipelineReady=False, performanceMeasured=False)


if __name__ == '__main__':
    BASE.mkdir(exist_ok=True)
    report = qualify()
    (BASE/'observed-instances.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({k: report[k] for k in ('passed', 'fullCaptureComplete', 'closedWorldFrames', 'stereoDraws',
        'stereoPrograms', 'layoutProgramPairs', 'inputLayouts', 'payloadsVerified', 'perFamilyDraws')}))
