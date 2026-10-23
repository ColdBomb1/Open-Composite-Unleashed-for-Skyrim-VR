"""Exact per-command constants must never inherit a previous command's bytes."""
from copy import deepcopy
import unittest
from afw_execution_records import command_state


class CommandConstants(unittest.TestCase):
    def setUp(self):
        self.states = {1: dict(vs=dict(bindings=[dict(slot=13, type=0, resource=3,
                                                    firstConstant=16, constantCount=16)]))}
        self.command = dict(state=1, constantSamples=[dict(stage='vs', slot=13, resource=3,
            firstConstant=16, constantCount=16, cpuContents=dict(available=True, sha256='first',
            provenance=dict(write=1)), cpuSnapshotScope='reflected_global')])

    def test_shared_binding_state_preserves_each_command(self):
        first = command_state(self.states, self.command)
        second_command = deepcopy(self.command)
        second_command['constantSamples'][0]['cpuContents'] = dict(available=True, sha256='second', provenance=dict(write=2))
        second = command_state(self.states, second_command)
        self.assertEqual(first['vs']['bindings'][0]['cpuContents']['sha256'], 'first')
        self.assertEqual(second['vs']['bindings'][0]['cpuContents']['sha256'], 'second')
        self.assertNotIn('cpuContents', self.states[1]['vs']['bindings'][0])

    def test_missing_bytes_cannot_reuse_previous_payload(self):
        command_state(self.states, self.command)
        missing = deepcopy(self.command)
        missing['constantSamples'][0]['cpuContents'] = dict(available=False, reason='gpu_write')
        self.assertFalse(command_state(self.states, missing)['vs']['bindings'][0]['cpuContents']['available'])

    def test_missing_duplicate_wrong_range_and_unknown_binding_reject(self):
        for change in ('missing', 'duplicate', 'range', 'resource', 'stage', 'slot'):
            command = deepcopy(self.command)
            if change == 'missing': command['constantSamples'] = []
            elif change == 'duplicate': command['constantSamples'] *= 2
            else:
                name = 'firstConstant' if change == 'range' else change
                command['constantSamples'][0][name] = 'ps' if change == 'stage' else 99
            with self.subTest(change=change), self.assertRaises(AssertionError):
                command_state(self.states, command)

    def test_legacy_state_snapshots_remain_supported(self):
        self.assertIs(command_state(self.states, dict(state=1)), self.states[1])


if __name__ == '__main__':
    unittest.main()
