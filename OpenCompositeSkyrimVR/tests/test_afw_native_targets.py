import copy
import json
from pathlib import Path
import unittest

from afw_native_targets import analyze
from verify_afw_compact_boundaries import ROOT


class NativeTargets(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        fixture = ROOT/'OpenCompositeSkyrimVR/tests/artifacts/v146-native-execution/ownership-hardware.json'
        result = json.loads(fixture.read_text(encoding='utf-8'))
        cls.rows = [json.loads(line) for line in (Path(result['capture'])/'execution.jsonl').read_text(encoding='utf-8').splitlines()]

    def test_aliases_are_preserved_but_same_size_is_not_ownership(self):
        result = analyze(self.rows)
        self.assertEqual(result['closedCommands'], 4)
        self.assertEqual({r['target'] for r in result['targetUses']}, {1, 2})
        self.assertFalse(result['compactAuthorized'])
        self.assertFalse(result['storageDomainInferred'])

    def test_missing_snapshot_is_rejected(self):
        rows = copy.deepcopy(self.rows)
        rows.pop(next(i for i, r in enumerate(rows) if r['event'] == 'native_targets'))
        with self.assertRaises(AssertionError):
            analyze(rows)

    def test_offscreen_trial_requires_explicit_matching_contract(self):
        rows = copy.deepcopy(self.rows)
        rows[0].update(readOnlyRendering=False, offscreenCompactSceneTrial=True,
                       offscreenNativeSizeReplay=False, visibleFinalColorRequired=True)
        with self.assertRaises(AssertionError):
            analyze(rows)
        result = analyze(rows, allow_offscreen_compact=True)
        self.assertEqual(result['closedCommands'], 4)
        self.assertTrue(result['offscreenCompactTrialObserved'])
        self.assertFalse(result['performanceMeasured'])
        self.assertFalse(result['compactAuthorized'])
        for key, value in (('offscreenCompactSceneTrial', False),
                           ('offscreenNativeSizeReplay', True),
                           ('visibleFinalColorRequired', False)):
            bad = copy.deepcopy(rows)
            bad[0][key] = value
            with self.assertRaises(AssertionError):
                analyze(bad, allow_offscreen_compact=True)

    def test_shader_views_join_underlying_resources(self):
        rows = copy.deepcopy(self.rows)
        witness = next(r for r in rows if r['event'] == 'native_targets')
        main, independent = witness['slots'][0]['resource'], witness['slots'][2]['resource']
        state = next(r for r in rows if r['event'] == 'state')
        state['ps']['bindings'] = [
            {'slot': 0, 'type': 2, 'view': {'resource': main}},
            {'slot': 1, 'type': 4, 'view': {'resource': independent}},
        ]
        result = analyze(rows)
        for phase in (3, 4):
            uses = {r['target']: r for r in result['targetUses'] if r['phase'] == phase}
            self.assertEqual(uses[1]['boundInput'], 2)
            self.assertEqual(uses[2]['boundInput'], 2)
            self.assertEqual(uses[16]['boundOutput'], 2)

    def test_duplicate_target_or_inferred_domain_is_rejected(self):
        for tamper in ('duplicate', 'authorization'):
            rows = copy.deepcopy(self.rows)
            witness = next(r for r in rows if r['event'] == 'native_targets')
            if tamper == 'duplicate':
                witness['slots'].append(witness['slots'][0])
            else:
                witness['compactAuthorized'] = True
            with self.assertRaises(AssertionError):
                analyze(rows)

    def test_unclosed_frame_cannot_qualify_commands(self):
        rows = copy.deepcopy(self.rows)
        last = next(r for r in reversed(rows) if r['event'] == 'frame_end')
        rows.remove(last)
        result = analyze(rows)
        self.assertEqual(result['closedCommands'], 3)
        self.assertEqual(result['excludedOpenFrameCommands'], 1)

    def test_changed_owner_requires_new_generation(self):
        rows = copy.deepcopy(self.rows)
        witnesses = [r for r in rows if r['event'] == 'native_targets']
        witnesses[1]['slots'][0]['resource'] = witnesses[1]['slots'][2]['resource']
        with self.assertRaises(AssertionError):
            analyze(rows)


if __name__ == '__main__':
    unittest.main()
