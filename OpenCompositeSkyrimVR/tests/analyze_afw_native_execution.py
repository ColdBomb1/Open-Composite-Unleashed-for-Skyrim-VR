"""Audit sampled execution without turning allocation shapes into ownership proof."""
from __future__ import annotations
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from afw_execution_records import command_state

STAGES = ('vs', 'ps', 'cs', 'gs', 'hs', 'ds')
PHASES = {0: 'unknown', 1: 'main_menu', 2: 'loading', 3: 'world', 4: 'menu'}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def binding_kind(binding):
    if binding.get('source') == 'executable_declaration':
        return {'constant_buffer': 0, 'shader_resource': 1, 'unordered_access': 2, 'sampler': 3}[binding['bindingClass']]
    value = binding.get('type')
    return 0 if value == 0 else 3 if value == 3 else 1 if value in (1, 2, 5, 7) else 2


def view_region(view, resources, role):
    if not view:
        return None
    allocation = resources[view['resource']]
    words, dimension = view['descriptor'], view['dimension']
    mip = 0
    if role == 'dsv':
        if dimension in (1, 2, 3, 4):
            mip = words[3]  # DSV has flags before its descriptor union.
    elif dimension in (2, 3, 4, 5, 8, 9, 10):
        mip = words[2]
    result = dict(resource=view['resource'], format=view['format'], dimension=dimension,
                  descriptor=words, mip=mip if 'width' in allocation else None, role=role)
    if 'width' in allocation:
        result.update(width=max(1, allocation['width'] >> mip),
                      height=max(1, allocation['height'] >> mip),
                      allocationWidth=allocation['width'], allocationHeight=allocation['height'])
    if 'bytes' in allocation:
        result.update(bufferBytes=allocation['bytes'])
    return result


def analyze(capture, declarations):
    rows = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
    assert rows[0]['event'] == 'header' and rows[0]['schema'] in (3, 4, 5, 6)
    shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    summary = next((r for r in reversed(rows) if r['event'] == 'summary'), None)
    commands = [r for r in rows if r['event'] == 'command']
    operations = [r for r in rows if r['event'] == 'resource_operation']
    begins = {(r['phase'], r['frame']): r for r in rows if r['event'] == 'frame_begin'}
    ends = {(r['phase'], r['frame']): r for r in rows if r['event'] == 'frame_end'}
    assert len(begins) == len([r for r in rows if r['event'] == 'frame_begin'])
    for key, end in ends.items():
        assert key in begins and end['commands'] == sum((r['phase'], r['frame']) == key for r in commands)
        if 'resourceOperations' in end:
            assert end['resourceOperations'] == sum((r['phase'], r['frame']) == key for r in operations)
    declared = {r['sha256']: r for r in json.loads(declarations.read_text(encoding='utf-8'))['programs']}
    assert set(shaders) <= set(declared) and all(declared[key]['valid'] for key in shaders)
    missing = defaultdict(Counter)
    programs = defaultdict(Counter)
    compute = defaultdict(lambda: dict(commands=Counter(), groups=Counter(), states=set(), uses=[], missing=0))
    viewport = Counter()
    extra = Counter()
    packed_unknown = defaultdict(Counter)
    packed_sizes = {(r['width'], r['height']) for r in resources.values()
                    if r.get('width', 0) == 2*r.get('height', 0) and r.get('height', 0) > 1024}
    frame_commands = defaultdict(list)
    for command in commands:
        state = command_state(states, command)
        phase = PHASES[command['phase']]
        frame_commands[(command['phase'], command['frame'])].append(command)
        for stage in STAGES:
            bound = state.get(stage)
            if not isinstance(bound, dict) or 'sha256' not in bound:
                if bound:
                    extra[f'{stage}:unobserved_identity'] += 1
                continue
            code = bound['sha256']
            programs[(stage, code)][phase] += 1
            occupied = {(binding_kind(b), b['slot']) for b in bound.get('bindings', [])}
            for binding in declared[code]['bindings']:
                if (binding['kind'], binding['slot']) not in occupied:
                    missing[(stage, code)][phase] += 1
            views = state.get('viewports', [])
            if len(views) == 1 and tuple(views[0][2:4]) in packed_sizes and not shaders[code].get('known'):
                packed_unknown[(stage, code)][phase] += 1
        for stage, present in zip(('gs', 'hs', 'ds'), state.get('unobservedExtraStages', [])):
            if present:
                extra[f'{stage}:presence_only'] += 1
        if command['phase'] == 3 and state['kind'] == 'raster':
            viewport[str(state['viewports'])] += 1
        if state['kind'] == 'compute' and isinstance(state.get('cs'), dict) and 'sha256' in state['cs']:
            code = state['cs']['sha256']
            entry = compute[code]
            entry['commands'][phase] += 1
            entry['groups'][tuple(command['groups'])] += 1
            entry['states'].add(command['state'])
            entry['uses'].append(command)
    program_rows = []
    for (stage, code), counts in programs.items():
        original = shaders[code]
        program_rows.append(dict(stage=stage, sha256=code, phases=dict(counts),
                                 catalog=original.get('catalog'),
                                 reflectedBindings=len(original['bindings']),
                                 declaredBindings=len(declared[code]['bindings']),
                                 omittedBindingUses=dict(missing[(stage, code)]),
                                 constantLayoutQualified=False))
    compute_rows = []
    for code, entry in compute.items():
        bindings = []
        # Schema 6 retains an exact snapshot at every command even when its
        # shader/resource binding state is shared with earlier commands.
        uses = entry['uses'] if rows[0]['schema'] >= 6 else [next(c for c in entry['uses'] if c['state'] == sid) for sid in sorted(entry['states'])]
        for command in uses:
            state_id = command['state']
            state = command_state(states, command)
            views = [dict(slot=b['slot'], access=binding_kind(b),
                          view=view_region(b.get('view'), resources, 'uav' if binding_kind(b) == 2 else 'srv'))
                     for b in state['cs'].get('bindings', []) if 'view' in b]
            bindings.append(dict(state=state_id, views=views, **({'commandOrder': command['order']} if rows[0]['schema'] >= 6 else {})))
            constants = []
            for b in state['cs'].get('bindings', []):
                if binding_kind(b) != 0:
                    continue
                content = b.get('cpuContents', {})
                constants.append(dict(slot=b['slot'], resource=b.get('resource'), firstConstant=b.get('firstConstant'),
                                      constantCount=b.get('constantCount'), cpuContents=content))
                if content.get('available'):
                    import struct
                    path = capture.parent / 'cpu-constants' / (content['sha256'] + '.bin')
                    assert digest(path) == content['sha256'] and path.stat().st_size == content['bytes']
                    data = path.read_bytes()
                    first = b['firstConstant']*16
                    end = min(len(data), first+b['constantCount']*16)
                    # A bounded exact register preview, not a heuristic rewrite
                    # recipe. Named ABI/layout and image-domain ownership still
                    # need separate evidence for any live substitution.
                    preview = data[first:min(end, first+96)]
                    constants[-1]['logicalPreview'] = dict(
                        availableBytes=max(0, end-first), sourceByteOffset=first,
                        uint32=list(struct.unpack('<'+'I'*(len(preview)//4), preview)),
                        namedLayoutInferred=False)
            bindings[-1]['constantBindings'] = constants
        compute_rows.append(dict(sha256=code, catalog=shaders[code].get('catalog'),
                                 numthreads=declared[code]['numthreads'], phases=dict(entry['commands']),
                                 nativeGroups=[dict(groups=list(groups), commands=count) for groups, count in entry['groups'].items()],
                                 states=bindings,
                                 missingRegisterBindings=dict(missing[('cs', code)]),
                                 outputFootprintQualified=False,
                                 dispatchFromNumthreadsAloneAllowed=False))
    frame_rows = []
    for key, begin in begins.items():
        cmds = frame_commands[key]
        frame_rows.append(dict(phase=PHASES[key[0]], frame=key[1], thread=begin['thread'], closed=key in ends,
                               commands=len(cmds), compute=sum(states[c['state']]['kind'] == 'compute' for c in cmds),
                               namedBoundaries=dict(Counter(states[c['state']].get('boundary') or 'none' for c in cmds))))
    return dict(schema=1, source=dict(path=str(capture.resolve()), sha256=digest(capture),
                                     declarations=str(declarations.resolve()), declarationSHA256=digest(declarations)),
                summary=summary, frames=frame_rows, programs=program_rows, compute=compute_rows,
                worldRasterViewports=dict(viewport), unobservedExtraStages=dict(extra),
                packedAllocationShapeCandidates=[list(size) for size in sorted(packed_sizes)],
                reflectionGapPrograms=sum(bool(counts) for counts in missing.values()),
                packedViewportUnknownPrograms=[dict(stage=s, sha256=h, phases=dict(n)) for (s, h), n in packed_unknown.items()],
                resourceOperations=dict(Counter(r['operation'] for r in operations)),
                sampledPhasesComplete=bool(summary and not summary['failed'] and summary['reason'] == 'complete'
                                          and summary['phaseFrames'][3] >= 6 and summary['phaseFrames'][4] >= 4
                                          and set(begins) == set(ends)),
                limitations=['Sampled commands are not whole-graph coverage.',
                             'Allocation dimensions are not ownership proof.',
                             'V137 omitted bindings in stripped engine shaders; declarations recover slots, not historical bound values.',
                             'GPU-written constant contents/indirect arguments are not inferred from CPU shadows.',
                             'Kernel output footprint is not its numthreads declaration.',
                             'Command-list bodies remain unobserved; context1 transfers are observed only in schema 4.',
                             'CPU register previews do not authorize value-based constant rewriting.'],
                wholePipelineReady=False, performanceMeasured=False)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('capture', type=Path)
    parser.add_argument('declarations', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    report = analyze(args.capture, args.declarations)
    args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({key: report[key] for key in ('sampledPhasesComplete', 'reflectionGapPrograms', 'unobservedExtraStages')}))
