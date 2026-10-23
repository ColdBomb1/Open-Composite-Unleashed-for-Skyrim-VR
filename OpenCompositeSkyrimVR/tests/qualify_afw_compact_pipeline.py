"""Join cached VS/PS/CS camera programs with exact closed-frame shared uploads.

This prepares transactions for explicit compact fixtures. It does not classify
native target ownership by size or grant whole-pipeline/runtime readiness.
"""
from collections import Counter, defaultdict
import json
import struct
from pathlib import Path

from afw_execution_records import command_state
from prepare_afw_compact_pipeline import BASE, CAPTURES, REPLAY
from verify_afw_compact_boundaries import sha


def qualify():
    job = json.loads((BASE / 'camera-job.json').read_text())
    results = [json.loads(x) for x in (BASE / 'camera-results.jsonl').read_text().splitlines()]
    requests = {r['ordinal']: r for r in job['requests']}
    assert len(results) == len(requests) == 379
    by_code = defaultdict(list)
    for r in results:
        q = requests[r['ordinal']]
        assert 'error' not in r and r['native']['matched'] and not r['liveReady']
        assert r['recipe'] == q['recipe'] and r['native']['reproducedSHA256'] == q['nativeSHA256']
        assert sha(Path(q['nativeBytecodeFile'])) == q['nativeSHA256']
        assert len(r['variants']) == 2
        for eye, v in enumerate(r['variants']):
            assert v['eye'] == eye and v['compatibleABI'] and v['compiled']
            assert sha(Path(v['bytecodeFile'])) == v['sha256']
        by_code[q['nativeSHA256']].append(r)
    programs = {}
    for code, rows in by_code.items():
        # The same native code can have distinct source recipes after compiler
        # elimination. Never choose one unless both compact outcomes agree.
        assert len({tuple(v['sha256'] for v in r['variants']) for r in rows}) == 1, code
        r = min(rows, key=lambda v: v['ordinal'])
        q = requests[r['ordinal']]
        stage = {'vs_5_0': 0, 'ps_5_0': 1, 'cs_5_0': 2}[q['recipe']['profile']]
        programs[code] = dict(nativeSHA256=code, nativeBytecodeFile=q['nativeBytecodeFile'],
            recipe=q['recipe'], stage=stage, variants=r['variants'],
            equivalentRecipeOrdinals=sorted(v['ordinal'] for v in rows), samples={}, dimensionsRequired=False)
    samples, uses, scenes = Counter(), Counter(), {}
    # Schema 6 supplies each command's actual bytes, rather than a mutable CB
    # state ID. The older full census contributes shaders, not these uploads.
    capture = CAPTURES[1]
    rows = [json.loads(x) for x in capture.read_text().splitlines()]
    assert rows[0]['schema'] == 6
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    ends = {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_end'}
    for command in rows:
        if command['event'] != 'command' or command['phase'] != 3 or (3, command['frame']) not in ends:
            continue
        state = command_state(states, command)
        pair = []
        for stage_name in ('vs', 'ps', 'cs'):
            bound = state.get(stage_name) or {}
            code = bound.get('sha256')
            if code not in programs:
                continue
            program, metadata = programs[code], shaders[code]
            uses[code] += 1
            shared = next((b for b in metadata['constantBuffers'] if b['name'] == 'SharedData::SharedData'), None)
            field = next((f for f in (shared or {}).get('fields', []) if f['name'] == 'SharedData::BufferDim'), None)
            program['dimensionsRequired'] = bool(field and field['used'])
            sample_key = None
            if program['dimensionsRequired']:
                decl = next(b for b in metadata['bindings'] if b['name'] == shared['name'])
                b = next(b for b in bound['bindings'] if b['type'] == 0 and b['slot'] == decl['slot'])
                cpu = b['cpuContents']
                assert cpu['available'] and not cpu['gpuReadback'] and not cpu['namedLayoutInferred']
                path = capture.parent / 'cpu-constants' / (cpu['sha256'] + '.bin')
                data = path.read_bytes()
                assert sha(path) == cpu['sha256'] and len(data) == cpu['bytes'] == resources[b['resource']]['bytes']
                offset = b['firstConstant'] * 16 + field['offset']
                dimensions = struct.unpack_from('<4f', data, offset)
                assert dimensions == (7294., 3647., struct.unpack('<f', struct.pack('<f', 1/7294))[0],
                                      struct.unpack('<f', struct.pack('<f', 1/3647))[0])
                assert field['bytes'] == 16 and shared['bytes'] <= b['constantCount']*16
                sample_key = f"{cpu['sha256']}:{b['firstConstant']}:{b['constantCount']}"
                program['samples'].setdefault(sample_key, dict(cpuPath=str(path), cpuSHA256=cpu['sha256'],
                    bytes=len(data), slot=b['slot'], logicalBytes=shared['bytes'], offset=field['offset'],
                    firstConstant=b['firstConstant'], constantCount=b['constantCount'],
                    nativeRoot=[7294, 3647], compactRoot=[3647, 3647], provenance=cpu['provenance']))
                samples[stage_name] += 1
            if stage_name in ('vs', 'ps'):
                pair.append((code, sample_key))
        if len(pair) == 2 and not any(state.get(s) for s in ('gs', 'hs', 'ds')) and command['kind'] in (2, 3):
            ia = state['inputAssembler']
            if not ia['layoutAvailable'] or not ia['elements']:
                continue
            key = json.dumps([pair, ia['elements']], sort_keys=True)
            scenes.setdefault(key, dict(vertex=pair[0][0], pixel=pair[1][0], vertexSample=pair[0][1], pixelSample=pair[1][1],
                elements=ia['elements'], instances=command['instances'], firstInstance=command['firstInstance'],
                frame=command['frame'], order=command['order'], viewport=state['viewports'], scissors=state['scissors']))
    for p in programs.values():
        p['samples'] = [dict(key=k, **v) for k, v in sorted(p['samples'].items())]
    return dict(passed=True, cameraJobFile=str(BASE / 'camera-job.json'), compilerSHA256=job['compilerSHA256'],
        nativeSource=str(REPLAY / 'camera-sources/native'), overlaySource=str(REPLAY / 'camera-sources/overlay'),
        catalogRecipeReplays=len(results), nativePrograms=len(programs), compactVariants=len(programs)*2,
        programsByStage=dict(Counter(p['stage'] for p in programs.values())),
        capture=str(capture), captureSHA256=sha(capture), capturedSharedDimensionUses=dict(samples),
        capturedSharedUploadCases=sum(len(p['samples']) for p in programs.values()),
        observedDimensionsPrograms=sum(bool(p['samples']) for p in programs.values()),
        programs=list(programs.values()), sceneCases=list(scenes.values()),
        wholePipelineReady=False, realScenePixelsQualified=False, liveOwnershipQualified=False, performanceMeasured=False)


if __name__ == '__main__':
    report = qualify()
    (BASE / 'pipeline-job.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({k: report[k] for k in ('nativePrograms', 'compactVariants', 'programsByStage',
        'catalogRecipeReplays', 'observedDimensionsPrograms', 'capturedSharedUploadCases', 'capturedSharedDimensionUses')}))
    print('scene transactions:', len(report['sceneCases']))
