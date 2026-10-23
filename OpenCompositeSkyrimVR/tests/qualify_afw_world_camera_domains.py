"""Describe actual reflected camera domains; no dimension-based ownership grant."""
from collections import Counter, defaultdict
import argparse
import hashlib
import json
from pathlib import Path
import struct

GLOBALS = {'VRValues', 'VS_PerFrame', 'FrameBuffer::PerFrame', 'SharedData::SharedData'}


def qualify(capture):
    rows = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
    shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    summary = next(r for r in reversed(rows) if r['event'] == 'summary')
    assert not summary['failed'] and summary['reason'] == 'complete'
    payloads, scope, programs, input_layouts = {}, defaultdict(Counter), {}, Counter()
    flags, dimension_fields, matrix_pairs = Counter(), defaultdict(Counter), defaultdict(Counter)

    def content(binding):
        snapshot = binding.get('cpuContents', {})
        if not snapshot.get('available'):
            return None
        digest = snapshot['sha256']
        if digest not in payloads:
            data = (capture.parent/'cpu-constants'/(digest+'.bin')).read_bytes()
            assert hashlib.sha256(data).hexdigest() == digest and len(data) == snapshot['bytes']
            assert not snapshot['gpuReadback'] and not snapshot['namedLayoutInferred']
            payloads[digest] = data
        data = payloads[digest]
        assert len(data) == resources[binding['resource']]['bytes']
        return data, binding['firstConstant']*16, digest

    def field(buffer, name, data, first):
        item = next((f for f in buffer['fields'] if f['name'].split('::')[-1] == name), None)
        if item is None:
            return None
        offset = first+item['offset']
        assert offset+item['bytes'] <= len(data)
        return data[offset:offset+item['bytes']]

    for command in rows:
        if command['event'] != 'command' or command['phase'] not in (3, 4):
            continue
        state, stereo = states[command['state']], None
        for stage in ('vs', 'ps', 'cs'):
            bound = state.get(stage) or {}
            shader = shaders.get(bound.get('sha256'))
            if not shader:
                continue
            layouts = {b['name']: b for b in shader['constantBuffers']}
            for declaration in shader['bindings']:
                name = declaration['name']
                if name not in GLOBALS or declaration['type'] != 0:
                    continue
                binding = next(b for b in bound['bindings'] if b['slot'] == declaration['slot'] and b['type'] == 0)
                observed = content(binding)
                if observed is None:
                    scope[(stage, name)]['missing'] += 1
                    continue
                data, first, digest = observed
                layout = layouts[name]
                assert first+layout['bytes'] <= len(data)
                scope[(stage, name)]['uses'] += 1
                scope[(stage, name)]['allocationBytes:'+str(len(data))] += 1
                scope[(stage, name)]['upload:'+digest] += 1
                for target in ('BufferDim', 'DynamicResolutionParams1', 'DynamicResolutionParams2'):
                    value = field(layout, target, data, first)
                    if value:
                        assert len(value) == 16
                        dimension_fields[(stage, name, target)][struct.unpack('<4f', value)] += 1
                if name == 'VRValues':
                    value = field(layout, 'StereoEnabled', data, first)
                    assert value is not None and len(value) == 4
                    selected = struct.unpack('<f', value)[0]
                    flags[(stage, selected)] += 1
                    if stage == 'vs':
                        stereo = selected
                for target in ('CameraView', 'CameraProj', 'CameraViewProj', 'CameraPreviousViewProjUnjittered', 'World', 'ViewProj'):
                    value = field(layout, target, data, first)
                    if value and len(value) == 128:
                        matrix_pairs[(stage, name, target)]['different' if value[:64] != value[64:] else 'equal'] += 1
        if state['kind'] != 'raster':
            continue
        shader = (state.get('vs') or {}).get('sha256')
        if stereo != 1 or not shader:
            continue
        item = programs.setdefault(shader, dict(sha256=shader, catalog=shaders[shader].get('catalog', []),
            draws=0, instances=Counter(), firstInstances=Counter(), topologies=Counter(), layouts=Counter()))
        item['draws'] += 1
        item['instances'][command.get('instances', 0)] += 1
        item['firstInstances'][command.get('firstInstance', 0)] += 1
        item['topologies'][state['topology']] += 1
        ia = state.get('inputAssembler')
        if ia is None:
            item['layouts']['not_captured'] += 1
        elif not ia['layoutAvailable']:
            item['layouts']['missing_creation'] += 1
        else:
            item['layouts']['available'] += 1
            signature = json.dumps(ia['elements'], sort_keys=True, separators=(',', ':'))
            input_layouts[signature] += 1
    result = dict(capture=str(capture.resolve()), captureSHA256=hashlib.sha256(capture.read_bytes()).hexdigest(),
        passed=True, cpuPayloadsVerified=len(payloads), sourceSummary=summary,
        globalUploads=[dict(stage=s, name=n, uses=v['uses'], missing=v['missing'],
            uniqueUploads=sum(k.startswith('upload:') for k in v),
            allocationSizes={k.split(':')[1]: c for k, c in v.items() if k.startswith('allocationBytes:')})
            for (s, n), v in sorted(scope.items())],
        stereoValues=[dict(stage=s, value=v, uses=count) for (s, v), count in sorted(flags.items())],
        dimensionFields=[dict(stage=s, buffer=n, field=f, values=[dict(value=v, uses=count) for v, count in sorted(c.items())])
            for (s, n, f), c in sorted(dimension_fields.items())],
        matrixPairs=[dict(stage=s, buffer=n, field=f, counts=dict(c)) for (s, n, f), c in sorted(matrix_pairs.items())],
        stereoVertexPrograms=sorted(programs.values(), key=lambda p: -p['draws']),
        observedInputLayouts=[dict(elements=json.loads(layout), draws=count) for layout, count in input_layouts.most_common()],
        nativeGameLayoutsQualified=False, wholePipelineReady=False, performanceMeasured=False)
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = qualify(args.capture)
    args.output.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({k: result[k] for k in ('passed', 'cpuPayloadsVerified', 'wholePipelineReady', 'performanceMeasured')}))
