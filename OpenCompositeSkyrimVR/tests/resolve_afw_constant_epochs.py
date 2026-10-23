"""Recover constant references only within an observed unchanged buffer epoch.

A later CPU snapshot can describe an earlier binding within the recorded write
scope of a closed sampled frame. Unobserved APIs are a limitation, so derived
references never grant live rewrite/freshness authority. Do not cross unsampled
frames, observed GPU writes, command lists or upload/copy/discard boundaries.
"""
from __future__ import annotations
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from analyze_afw_native_execution import STAGES, binding_kind
from afw_execution_records import command_state


def resolve(capture):
    rows = [json.loads(line) for line in capture.read_text(encoding='utf-8').splitlines()]
    assert rows[0]['schema'] in (4, 5, 6)
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    shaders = {r['sha256']: r for r in rows if r['event'] == 'shader'}
    frames = {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_end'}
    assert frames == {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_begin'}
    checked = set()
    output, content_table = {}, {}
    counts, named = Counter(), Counter()
    events = defaultdict(list)
    for r in rows:
        if r['event'] in ('command', 'resource_operation'):
            events[r['phase'], r['frame']].append(r)
    for frame, frame_events in events.items():
        assert frame in frames
        epoch = defaultdict(int)
        samples = {}
        uses = []
        whole_context_barrier = 0
        for r in sorted(frame_events, key=lambda x: x['order']):
            if r['event'] == 'resource_operation':
                op = r['operation']
                if op == 'ExecuteCommandList':
                    whole_context_barrier = r['order']
                elif op != 'GenerateMips' and (op not in ('Map', 'Unmap') or op == 'Unmap' or r.get('mapType') != 1):
                    # Map can fail or be a read; conservative barriers never
                    # invent unchanged contents across an uncertain mutation.
                    epoch[r['destination']] = r['order']
                continue
            state = command_state(states, r)
            for stage in STAGES:
                program = state.get(stage)
                if not program:
                    continue
                for binding in program.get('bindings', []):
                    if binding_kind(binding) != 0:
                        continue
                    resource = binding.get('resource', 0)
                    if not resource:
                        counts['nullBindings'] += 1
                        continue
                    token = (resource, epoch[resource], whole_context_barrier)
                    content = binding.get('cpuContents', {})
                    if content.get('available'):
                        key = (content['sha256'], content['bytes'])
                        if key not in checked:
                            path = capture.parent/'cpu-constants'/(key[0]+'.bin')
                            data = path.read_bytes()
                            assert len(data) == key[1] == resources[resource]['bytes']
                            assert hashlib.sha256(data).hexdigest() == key[0]
                            checked.add(key)
                        previous = samples.get(token)
                        assert previous is None or previous['content']['sha256'] == content['sha256'], 'Conflicting snapshots without an observed write'
                        samples[token] = dict(content=content, order=r['order'], stage=stage, slot=binding['slot'], state=r['state'])
                    uses.append((r, stage, program['sha256'], binding, token))
            # A bound output is a conservative GPU-write barrier even when a
            # shader branch may not write. Never carry CPU bytes through it.
            writes = {v['resource'] for v in state.get('outputs', []) if v}
            for stage in STAGES:
                for binding in (state.get(stage) or {}).get('bindings', []):
                    if binding_kind(binding) == 2 and binding.get('view'):
                        writes.add(binding['view']['resource'])
            for resource in writes:
                epoch[resource] = r['order']
        for command, stage, code, binding, token in uses:
            observed = binding.get('cpuContents', {}).get('available', False)
            snapshot = samples.get(token)
            category = 'directSnapshot' if observed else 'resolvedFromUnchangedEpoch' if snapshot else 'unresolved'
            counts[category] += 1
            # Keep only derived references; direct snapshots remain in raw data.
            if category != 'resolvedFromUnchangedEpoch':
                continue
            names = [b.get('name') for b in shaders[code]['bindings'] if b.get('type') == 0 and
                     b['slot'] <= binding['slot'] < b['slot']+b.get('count', 1)]
            for name in names:
                named[name] += 1
            content = snapshot['content']
            digest = content['sha256']
            content_table.setdefault(digest, content)
            # Preserve all use orders, but share the identical state/epoch
            # reference and payload metadata instead of expanding it per draw.
            key = (frame, command['state'], stage, binding['slot'], token, snapshot['order'])
            reference = output.setdefault(key, dict(phase=frame[0], frame=frame[1], orders=[], state=command['state'],
                stage=stage, code=code, slot=binding['slot'], resource=binding['resource'], names=names,
                firstConstant=binding['firstConstant'], constantCount=binding['constantCount'],
                cpuSHA256=digest, snapshotOrder=snapshot['order'],
                lastWriteOrder=token[1], commandListBarrier=token[2],
                liveRewriteQualified=False))
            reference['orders'].append(command['order'])
    return dict(schema=2, capture=str(capture.resolve()), captureSHA256=hashlib.sha256(capture.read_bytes()).hexdigest(),
        counts=dict(counts), namedResolvedUses=dict(named), references=list(output.values()), cpuContents=content_table,
        proof='same resource and recorded write epoch inside one closed sampled frame; observed APIs only',
        wholePipelineReady=False, performanceMeasured=False,
        limitations=['No recovery across unsampled frames or any observed write barrier.',
                     'CopyStructureCount and stream-output writes are outside the current resource observer; derived bytes are not live freshness proof.',
                     'Unresolved per-draw matrices and GPU-written data remain unavailable.',
                     'An unchanged byte reference is not a compact shader or camera-layout qualification.'])


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('capture', type=Path)
    p.add_argument('output', type=Path)
    args = p.parse_args()
    result = resolve(args.capture)
    args.output.write_text(json.dumps(result, separators=(',', ':'))+'\n', encoding='utf-8')
    print(json.dumps(dict(counts=result['counts'], namedResolvedUses=result['namedResolvedUses'])))
