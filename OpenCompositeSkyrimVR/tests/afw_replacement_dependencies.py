"""Find native consumers that need routing before a private image can replace it.

This analyzes saved API evidence, not pixels or GPU timings. Candidate writes
come from a supplied target policy; they are NOT proof of successful production.
V299 did not persist blend masks/query/SO state, so this is deliberately not a
live replacement authorization. Resource versions survive frame boundaries.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path


def resource(view):
    return (view or {}).get('resource', 0)


def access(state):
    reads, writes = set(), set()
    unknown = False
    for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
        program = state.get(stage)
        if not program:
            continue
        if 'bindings' not in program:
            unknown = True
        for binding in program.get('bindings', []):
            item = resource(binding.get('view'))
            kind = binding.get('type')
            if item and (kind in (1, 2, 5, 7) or binding.get('bindingClass') == 'shader_resource'):
                reads.add(item)
            elif item and (kind in (4, 6, 8, 9, 10, 11, 13) or binding.get('bindingClass') == 'unordered_access'):
                reads.add(item)  # A UAV declaration does not prove write-only use.
                writes.add(item)
            elif item and kind is None:
                unknown = True
    if state.get('kind') == 'raster':
        # Bound color is a conservative potential write; V299 lacks blend masks.
        if state.get('ps'):
            writes.update(resource(v) for v in state.get('outputs', []))
        depth = resource(state.get('depth'))
        ds = state.get('depthStencil', {})
        if depth and (ds.get('depthEnabled') or ds.get('stencilEnabled')):
            reads.add(depth)
            descriptor = (state.get('depth') or {}).get('descriptor', [])
            flags = descriptor[2] if len(descriptor) > 2 else 0
            depth_write = ds.get('depthEnabled') and ds.get('depthWriteMask') and not flags & 1
            stencil_write = ds.get('stencilEnabled') and ds.get('stencilWriteMask') and not flags & 2 and any(
                value != 1 for key in ('frontOperations', 'backOperations') for value in ds.get(key, []))
            if depth_write or stencil_write:
                writes.add(depth)
    reads.discard(0)
    writes.discard(0)
    return reads, writes, unknown


def analyze(rows, targets, phase=3):
    states, slots, descriptors = {}, {}, {}
    stale, edges, first, counts = set(), Counter(), {}, Counter()
    frames = set()

    def edge(row, source, kind, destination=0):
        key = (kind, source, destination)
        edges[key] += 1
        first.setdefault(key, {k: row[k] for k in ('frame', 'order', 'ordinal', 'kind') if k in row})

    for row in rows:
        event = row.get('event')
        if event == 'state':
            states[row['id']] = row
        elif event == 'resource':
            descriptors[row['id']] = row
        elif event == 'native_targets':
            slots.update({s['resource']: (s['kind'], s['target']) for s in row['slots']})
        if row.get('phase') != phase:
            continue
        if event == 'command':
            frames.add(row['frame'])
            state = states[row['state']]
            reads, writes, unknown = access(state)
            candidate = bool(writes) and not unknown and all(slots.get(w) in targets for w in writes)
            if candidate:
                counts['potentialOwnedCommands'] += 1
                stale.update(writes)
            else:
                counts['nativeOrUnresolvedCommands'] += 1
                for source in reads & stale:
                    for destination in writes or {0}:
                        edge(row, source, 'native_command_reads_private_version', destination)
                for destination in writes & stale:
                    edge(row, destination, 'native_partial_write_after_private')
            if unknown:
                counts['unknownBindingCommands'] += 1
        elif event == 'resource_operation':
            operation = row['operation']
            destination = row.get('destination') or resource(row.get('view'))
            source = row.get('source', 0)
            if operation in ('CopyResource', 'CopySubresourceRegion', 'CopySubresourceRegion1', 'ResolveSubresource'):
                if source in stale:
                    edge(row, source, 'transfer_requires_private_source', destination)
                    stale.add(destination)
                elif operation == 'CopyResource':
                    stale.discard(destination)
            elif operation in ('ClearRenderTargetView', 'ClearUnorderedAccessViewFloat', 'ClearUnorderedAccessViewUint'):
                # Only a whole single-mip/slice view can establish an entire
                # allocation. Conservatively leave depth clears/subrects stale.
                desc = descriptors.get(destination, {})
                if desc.get('mips') == 1 and desc.get('arraySize') == 1:
                    stale.discard(destination)
            elif operation == 'Map' and row.get('mapType') in (1, 3) and destination in stale:
                edge(row, destination, 'native_cpu_read_of_private_version')
            elif operation == 'ExecuteCommandList':
                counts['unobservedCommandLists'] += 1
    def label(item):
        return {'resource': item, 'target': list(slots[item]) if item in slots else None}
    dependencies = [dict(kind=k[0], source=label(k[1]), destination=label(k[2]), count=n, first=first[k])
                    for k, n in edges.most_common()]
    return dict(scope='offline conservative target-policy dependency analysis',
                authorizedForReplacement=False, performanceMeasured=False,
                missingEvidence=['per-command private-write receipts', 'blend masks', 'query/predication/SO state'],
                frames=sorted(frames), counts=dict(counts), dependencies=dependencies)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('execution', type=Path)
    p.add_argument('job', type=Path)
    p.add_argument('output', type=Path)
    a = p.parse_args()
    job = json.loads(a.job.read_text())
    targets = {(r['kind'], r['target']) for r in job['rules']}
    with a.execution.open() as f:
        result = analyze((json.loads(line) for line in f), targets)
    with a.execution.open('rb') as f:
        result['sourceSHA256'] = hashlib.file_digest(f, 'sha256').hexdigest()
    with a.job.open('rb') as f:
        result['jobSHA256'] = hashlib.file_digest(f, 'sha256').hexdigest()
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(result, indent=2))
    print(json.dumps({k: result[k] for k in ('frames', 'counts', 'authorizedForReplacement')}))
    print('Dependency groups:', len(result['dependencies']))


if __name__ == '__main__':
    main()
