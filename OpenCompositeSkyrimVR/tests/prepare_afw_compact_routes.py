"""Resolve the captured command graph before wiring compact companions live.

Reachability is a work list for integration, NOT allocation permission. Native
target IDs have producer rules; a newly reached provider output still requires
its own rule. The desktop/XR branch starts after final native target 114.
"""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT/'OpenCompositeSkyrimVR/tests/artifacts'
BASE = ART/'v152-compact-routing'
CAPTURE = ART/'v150-native-execution/runtime/79948-1715674250/execution.jsonl'
STAGES = ('vs', 'ps', 'cs', 'gs', 'hs', 'ds')
READ_TYPES = {1, 2, 5, 7}
WRITE_TYPES = {4, 6, 8, 9, 10, 11}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def resources(state):
    reads, writes = set(), set()
    for view in state.get('outputs', []):
        if view:
            writes.add(view['resource'])
    if state.get('depth'):
        writes.add(state['depth']['resource'])
    for stage in STAGES:
        for binding in (state.get(stage) or {}).get('bindings', []):
            view = binding.get('view')
            if not view:
                continue
            kind = binding.get('bindingClass')
            if binding['type'] in READ_TYPES or kind == 'shader_resource':
                reads.add(view['resource'])
            elif binding['type'] in WRITE_TYPES or kind == 'unordered_access':
                writes.add(view['resource'])
    return reads, writes


def prepare(*, base=BASE, capture=CAPTURE):
    rows = [json.loads(line) for line in capture.read_text().splitlines()]
    assert rows[-1]['reason'] == 'complete' and not rows[-1]['failed']
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    desc = {r['id']: r for r in rows if r['event'] == 'resource'}
    slots = [r for r in rows if r['event'] == 'native_targets']
    assert len(slots) == 4 and all(s['slots'] == slots[0]['slots'] for s in slots)
    by_key = {(s['kind'], s['target']): s['resource'] for s in slots[0]['slots']}
    keys = defaultdict(list)
    for key, resource in by_key.items():
        keys[resource].append(key)
    owned = json.loads((ART/'v147-owned-pipeline/owned-targets.json').read_text())
    native_rules = {by_key[r['kind'], r['target']]: r for r in owned['rules']}
    seeds = {resource for resource, rule in native_rules.items() if rule['storage'] == 1}
    final = by_key[0, 114]
    bank = {p['nativeSHA256']: p for p in json.loads((ART/'v145-pipeline-domain/pipeline-job.json').read_text())['programs']}
    commands = [r for r in rows if r['event'] == 'command']
    operations = [r for r in rows if r['event'] == 'resource_operation']
    io = {s: resources(state) for s, state in states.items()}
    reached = set(seeds)
    edges = [(read - {final}, write) for read, write in io.values()]
    edges += [({o['source']} - {0, final}, {o['destination']} - {0}) for o in operations if o['source']]
    while True:
        more = set().union(*(write for read, write in edges if (read | write) & reached)) - reached
        if not more:
            break
        reached |= more
    selected = [c for c in commands if io[c['state']][1] & reached]
    grouped = defaultdict(list)
    for c in selected:
        state = states[c['state']]
        signature = tuple((state.get(s) or {}).get('sha256') for s in STAGES)
        grouped[signature].append(c)
    families = []
    for signature, group in grouped.items():
        used_states = {c['state'] for c in group}
        reads = set().union(*(io[s][0] for s in used_states))
        writes = set().union(*(io[s][1] for s in used_states))
        families.append(dict(programs=dict(zip(STAGES, signature)), count=len(group),
            kinds=dict(Counter(c['kind'] for c in group)),
            reads=sorted(reads), writes=sorted(writes),
            outputKeys={str(r): keys[r] for r in writes if r in keys},
            missingCameraVariants=[s for s in signature if s and s not in bank],
            example=dict(frame=group[0]['frame'], order=group[0]['order'], state=group[0]['state'])))
    transfers = [o for o in operations if (o['destination'] or (o.get('view') or {}).get('resource')) in reached
                 and o['operation'] not in ('Map', 'Unmap')]
    input_resources = set().union(*(io[c['state']][0] for c in selected))
    external_inputs = input_resources - reached
    external_producers = []
    for c in commands:
        read, write = io[c['state']]
        if write & external_inputs:
            external_producers.append(dict(frame=c['frame'], order=c['order'], state=c['state'],
                reads=sorted(read), writes=sorted(write), programs={s:(states[c['state']].get(s) or {}).get('sha256') for s in STAGES}))
    report = dict(schema=1, capture=str(capture), captureSHA256=sha(capture),
        selectedCommands=len(selected), totalCommands=len(commands),
        nativeOwnedSeeds=len(seeds), reachedResources=len(reached), finalResource=final,
        families=families, transfers=transfers,
        reached=[dict(resource=r, descriptor=desc[r], nativeKeys=keys[r],
            nativeRule=native_rules.get(r)) for r in sorted(reached)],
        sharedInputs=[dict(resource=r, descriptor=desc[r], nativeKeys=keys[r]) for r in sorted(external_inputs)],
        sharedProducerCommands=external_producers,
        wholePipelineReady=False, resourceReachabilityIsNotOwnership=True, performanceMeasured=False)
    base.mkdir(exist_ok=True)
    (base/'routes.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps({k:report[k] for k in ('selectedCommands','totalCommands','nativeOwnedSeeds','reachedResources')}))
    print('Provider outputs:', [(r, desc[r]['kind'], desc[r].get('width'), desc[r].get('height')) for r in sorted(reached) if r not in native_rules])
    unknown = Counter(s for f in families for s in f['missingCameraVariants'])
    print('Native adapter programs:', json.dumps(unknown, indent=2))
    print('Transfers:', Counter(o['operation'] for o in transfers))
    return report


if __name__ == '__main__':
    prepare()
