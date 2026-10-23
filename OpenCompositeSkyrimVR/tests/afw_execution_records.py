"""Resolve schema-6 command snapshots without altering raw binding-state IDs."""
from copy import deepcopy

STAGES = ('vs', 'ps', 'cs', 'gs', 'hs', 'ds')


def command_state(states, command):
    original = states[command['state']]
    if 'constantSamples' not in command:
        return original
    state = deepcopy(original)
    expected = {(stage, b['slot']): b for stage in STAGES
                for b in (state.get(stage) or {}).get('bindings', [])
                if 'firstConstant' in b}
    seen = set()
    for sample in command['constantSamples']:
        key = (sample['stage'], sample['slot'])
        assert key in expected and key not in seen, 'Unknown or duplicate command constant binding'
        seen.add(key)
        binding = expected[key]
        assert all(binding[name] == sample[name] for name in ('resource', 'firstConstant', 'constantCount'))
        assert 'cpuContents' not in binding, 'Mixed state/command snapshot schema'
        binding['cpuContents'] = sample['cpuContents']
        if 'cpuSnapshotScope' in sample:
            binding['cpuSnapshotScope'] = sample['cpuSnapshotScope']
    assert seen == set(expected), 'Missing exact command constant snapshot'
    return state
