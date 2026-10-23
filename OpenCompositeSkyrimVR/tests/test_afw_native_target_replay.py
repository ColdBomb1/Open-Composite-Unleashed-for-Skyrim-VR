import json
from pathlib import Path
import unittest
from afw_native_target_replay import BASE, CODE, compare, configuration, replay


class NativeTargetReplayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.code = CODE.read_bytes()
        cls.observed = json.loads((BASE / 'run-20261002-085413-824/target-domain-report-resolved.json').read_text())
        cls.native = replay(cls.code, configuration(3647, 3647))
        cls.compact = replay(cls.code, configuration(3647, 3647), True, True)

    @staticmethod
    def targets(result):
        return {(r['kind'], r['id']): r for r in result['targets']}

    def test_both_observed_native_generations_match(self):
        for generation in (1, 2):
            result = compare(self.native, self.observed, generation)
            self.assertTrue(result['complete'], result['mismatches'])
            self.assertEqual(104, len(result['matched']))
            self.assertEqual(10, len(result['excluded']))

    def test_preserves_physical_eye_grid(self):
        n, c = self.targets(self.native), self.targets(self.compact)
        self.assertEqual((7294, 3647), (n[0, 1]['width'], n[0, 1]['height']))
        self.assertEqual((3647, 3647), (c[0, 1]['width'], c[0, 1]['height']))
        self.assertEqual((3647, 3647), (c[1, 0]['width'], c[1, 0]['height']))

    def test_native_bloom_rounding_is_not_width_halving(self):
        n, c = self.targets(self.native), self.targets(self.compact)
        # A later odd level makes simple width-halving observably wrong.
        self.assertEqual((29, 15), (n[0, 29]['width'], n[0, 29]['height']))
        self.assertEqual((15, 15), (c[0, 29]['width'], c[0, 29]['height']))
        self.assertNotEqual(n[0, 29]['width'] // 2, c[0, 29]['width'])

    def test_independent_targets_match_native_dimensions(self):
        n, c = self.targets(self.native), self.targets(self.compact)
        for kind, index in [(0, 16), (0, 17), (0, 76), (0, 105), (0, 115), (0, 116), (0, 117), (0, 118), (1, 2), (1, 9), (1, 11)]:
            self.assertEqual((n[kind, index]['width'], n[kind, index]['height']),
                             (c[kind, index]['width'], c[kind, index]['height']))

    def test_compact_aliases_derive_compact_parent(self):
        for w, h in [(97, 53), (53, 97), (2000, 2000), (3647, 3647)]:
            result = self.targets(replay(self.code, configuration(w, h), True, True))
            parent = result[0, 49]
            aliases = [r for r in result.values() if r.get('mipLevel', -1) != -1]
            self.assertTrue(aliases)
            for r in aliases:
                self.assertEqual(49, r['aliasTarget'])
                self.assertEqual((max(1, parent['width'] >> r['mipLevel']), max(1, parent['height'] >> r['mipLevel'])),
                                 (r['width'], r['height']))

    def test_early_producer_reduces_mip_count_without_invalid_alias(self):
        n = replay(self.code, configuration(97, 53))
        c = replay(self.code, configuration(97, 53), True, True)
        aliases = lambda result: [r['id'] for r in result['targets'] if r.get('mipLevel', -1) != -1]
        self.assertEqual(8, len(aliases(n)))
        self.assertEqual(7, len(aliases(c)))

    def test_code_and_grid_must_be_qualified(self):
        bad = bytearray(self.code)
        bad[0] ^= 1
        with self.assertRaisesRegex(ValueError, 'identity'):
            replay(bytes(bad), configuration(3647, 3647))
        with self.assertRaisesRegex(ValueError, 'same-grid'):
            replay(self.code, configuration(9000, 3647))
        with self.assertRaisesRegex(ValueError, 'absent'):
            compare(self.native, self.observed, 3)


if __name__ == '__main__':
    unittest.main()
