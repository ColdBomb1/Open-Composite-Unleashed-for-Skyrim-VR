"""Join verified native target slots to issued work in the same capture.

Ownership IDs do not classify compact scene/UI/history storage. Partial frames
are excluded, never promoted into closed execution evidence.
"""
from collections import Counter, defaultdict

from afw_execution_records import command_state
from analyze_afw_native_execution import binding_kind


def analyze(rows, *, allow_offscreen_compact=False):
    header = rows[0]
    assert header['schema'] == 6 and header['nativeTargetOwnership'] and header['shortPhasePairs']
    # A compact companion trial adds private offscreen GPU work while the
    # guarded recorder still records native commands. Require explicit caller
    # authorization plus the matching header; never treat it as passive timing.
    offscreen_compact = not header['readOnlyRendering']
    if offscreen_compact:
        assert allow_offscreen_compact
        assert header.get('offscreenCompactSceneTrial') is True
        assert header.get('offscreenNativeSizeReplay') is False
        assert header.get('visibleFinalColorRequired') is True
    resources = {r['id']: r for r in rows if r['event'] == 'resource'}
    states = {r['id']: r for r in rows if r['event'] == 'state'}
    begins = {(r['phase'], r['frame']) for r in rows if r['event'] == 'frame_begin'}
    ends = {(r['phase'], r['frame']): r for r in rows if r['event'] == 'frame_end'}
    snapshots, previous = {}, None
    for r in (r for r in rows if r['event'] == 'native_targets'):
        key = r['phase'], r['frame']
        assert key in begins and key not in snapshots
        assert r['ownershipSource'] == 'verified_native_renderer_slots'
        assert not r['storageDomainInferred'] and not r['compactAuthorized']
        assert r['generation'] > 0
        ids, by_resource, main = set(), defaultdict(list), None
        for slot in r['slots']:
            kind, target, resource = slot['kind'], slot['target'], slot['resource']
            assert kind in (0, 1) and 0 <= target < (125 if kind == 0 else 21)
            assert (kind, target) not in ids
            ids.add((kind, target))
            desc = resources[resource]
            assert desc['kind'] == 3 and desc['width'] > 0 and desc['height'] > 0
            by_resource[resource].append(dict(kind=kind, target=target))
            if (kind, target) == (0, 1):
                main = resource
        assert main is not None
        if previous:
            assert r['generation'] >= previous[0]
            assert (main == previous[1]) == (r['generation'] == previous[0])
        previous = r['generation'], main
        snapshots[key] = dict(generation=r['generation'], slots=r['slots'], resources=dict(by_resource))
    closed = set(ends)
    assert closed <= set(snapshots)
    commands = Counter((r['phase'], r['frame']) for r in rows if r['event'] == 'command')
    operations = Counter((r['phase'], r['frame']) for r in rows if r['event'] == 'resource_operation')
    for key, r in ends.items():
        assert r['commands'] == commands[key] and r['resourceOperations'] == operations[key]
    uses, passes = defaultdict(Counter), Counter()
    unregistered_writes = Counter()
    for command in (r for r in rows if r['event'] == 'command' and (r['phase'], r['frame']) in closed):
        key = command['phase'], command['frame']
        state = command_state(states, command)
        writes = {v['resource'] for v in state.get('outputs', []) if v}
        if state.get('depth'):
            writes.add(state['depth']['resource'])
        reads = set()
        for stage in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'):
            for binding in (state.get(stage) or {}).get('bindings', []):
                # CBs bind resources directly; SRVs/UAVs bind typed views.
                # Use the underlying texture identity retained in that view.
                resource = (binding.get('view') or {}).get('resource', binding.get('resource'))
                if not resource:
                    continue
                if binding_kind(binding) == 2:
                    writes.add(resource)
                elif binding_kind(binding) == 1:
                    reads.add(resource)
        owned = snapshots[key]['resources']
        for direction, selected in (('boundInput', reads), ('boundOutput', writes)):
            for resource in selected:
                if resource in owned:
                    for slot in owned[resource]:
                        uses[(command['phase'], snapshots[key]['generation'], slot['kind'], slot['target'], resource)][direction] += 1
                elif direction == 'boundOutput':
                    unregistered_writes[resource] += 1
        # Record the actual shader/output relationship. No same-size ownership
        # guesses or permission to run an unknown program on compact resources.
        codes = tuple((state.get(s) or {}).get('sha256') for s in ('vs', 'ps', 'cs', 'gs', 'hs', 'ds'))
        passes[(command['phase'], snapshots[key]['generation'], codes, tuple(sorted(writes)))] += 1
    return dict(closedFrames=[dict(phase=k[0], frame=k[1], generation=snapshots[k]['generation'], slots=snapshots[k]['slots']) for k in sorted(closed)],
        targetUses=[dict(phase=k[0], generation=k[1], kind=k[2], target=k[3], resource=k[4], **v) for k, v in sorted(uses.items())],
        issuedPasses=[dict(phase=k[0], generation=k[1], programs=dict(zip(('vs', 'ps', 'cs', 'gs', 'hs', 'ds'), k[2])),
            boundOutputs=list(k[3]), commands=v) for k, v in sorted(passes.items(), key=lambda p: str(p[0]))],
        unregisteredOutputBindings=[dict(resource=k, commands=v) for k, v in sorted(unregistered_writes.items())],
        closedCommands=sum(commands[k] for k in closed),
        excludedOpenFrameCommands=sum(v for k, v in commands.items() if k not in closed),
        ownershipJoinedForClosedFrames=True, storageDomainInferred=False, compactAuthorized=False,
        offscreenCompactTrialObserved=offscreen_compact,
        wholePipelineReady=False, performanceMeasured=False)
