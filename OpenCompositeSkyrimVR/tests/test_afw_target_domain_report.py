import struct
import unittest
from afw_target_domain_report import report, TAG


INSTALL = TAG + 'installed colorRVA=dbc440 depthRVA=dbc860 colorBytes=40 depthBytes=28 readOnly=true limit=2048'


def row(ordinal=1, kind=0, id=1, **changes):
    raw = bytearray(40 if kind == 0 else 28)
    struct.pack_into('<II', raw, 0, 7294, 3647)
    if not kind:
        struct.pack_into('<iI', raw, 16, -1, 0)
    v = dict(ordinal=ordinal, kind=kind, id=id, thread=123, renderer='100000', caller='200000', callerRVA='1325d10',
             props=raw.hex(), readable='true', unchanged='true', texture='300000', valid='true',
             width=7294, height=3647, format=28, mips=1, array=1, samples=1, quality=0, usage=0, bind=40, cpu=0, misc=0)
    v.update(changes)
    return TAG + 'record ' + ' '.join(f'{k}={value}' for k, value in v.items())


class TargetDomainTests(unittest.TestCase):
    def test_native_grid(self):
        r = report(INSTALL + '\n' + row() + '\n' + row(2, kind=1, id=0))
        self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual(r['mainGenerations'][0]['eyeWidth'], 3647)
        self.assertFalse(r['allocationMutation'])
        self.assertTrue(all(not x['mutateAuthorized'] for x in r['records']))

    def test_ui_not_classified_by_same_dimensions(self):
        r = report(INSTALL + '\n' + row() + '\n' + row(2, id=115))
        self.assertEqual(r['records'][1]['plan'], 'preserve_independent_UI_allocation')

    def test_unknown_matching_size_not_authorized(self):
        r = report(INSTALL + '\n' + row() + '\n' + row(2, id=42))
        self.assertEqual(r['records'][1]['plan'], 'same_grid_is_not_domain_proof')

    def test_alias_identity_retained(self):
        raw = bytearray(40)
        struct.pack_into('<II', raw, 0, 7294, 3647)
        struct.pack_into('<iI', raw, 16, 2, 1)
        r = report(INSTALL + '\n' + row() + '\n' + row(2, id=6, props=raw.hex()))
        self.assertEqual(r['records'][1]['aliasTarget'], 1)
        self.assertEqual(r['records'][1]['plan'], 'alias_dependency_requires_view_and_source_audit')

    def test_native_alias_without_owned_texture(self):
        raw = bytearray(40)
        struct.pack_into('<II', raw, 0, 3647, 1823)
        struct.pack_into('<iI', raw, 16, 1, 49)
        text = '\n'.join([INSTALL, row(), row(2, id=49, mips=13),
                          row(3, id=51, props=raw.hex(), valid='false', texture='0', width=0,
                              height=0, format=0, mips=0, array=0, samples=0, bind=0)])
        r = report(text)
        self.assertTrue(r['complete'], r['reasons'])
        self.assertFalse(r['records'][2]['valid'])
        self.assertEqual(r['records'][2]['derivedMipDimensions'], [3647, 1823])
        self.assertFalse(r['aliasViewDescriptorsObserved'])
        self.assertEqual(r['aliasPropertiesCount'], 1)

    def test_alias_missing_parent_or_wrong_dimensions_rejected(self):
        raw = bytearray(40)
        struct.pack_into('<II', raw, 0, 3647, 1823)
        struct.pack_into('<iI', raw, 16, 1, 49)
        for middle in ('', row(2, id=49, mips=1) + '\n'):
            ordinal = 2 if not middle else 3
            r = report(INSTALL + '\n' + row() + '\n' + middle + row(ordinal, id=51, props=raw.hex()))
            self.assertFalse(r['complete'])

    def test_captured_v125_run(self):
        from pathlib import Path
        log = Path(__file__).parent / 'artifacts/v125-single-eye-domain/run-20261002-085413-824/AFWTargetDomainAudit.log'
        if not log.exists():
            self.skipTest('local archived run not present')
        r = report(log.read_text(encoding='utf-8-sig'))
        self.assertTrue(r['complete'], r['reasons'])
        self.assertEqual((r['ownedDescriptorCount'], r['aliasPropertiesCount']), (206, 22))
        self.assertEqual(len(r['mainGenerations']), 2)

    def test_numeric_booleans_and_log_order(self):
        r = report(INSTALL + '\n' + row(2, kind=1, id=0, unchanged='1', readable='1', valid='1') + '\n' + row())
        self.assertTrue(r['complete'])

    def test_failure_and_unknown_rejected(self):
        for field in ('readable', 'unchanged', 'valid'):
            for value in ('false', '0', 'unknown'):
                self.assertFalse(report(INSTALL + '\n' + row(**{field: value}))['complete'])

    def test_truncated_vr_tail_rejected(self):
        for kind, size in ((0, 28), (1, 16)):
            self.assertFalse(report(INSTALL + '\n' + row(kind=kind, props=bytes(size).hex()))['complete'])

    def test_overflow_gap_duplicate_and_prefix_rejected(self):
        for text in (INSTALL + '\n' + row(2), INSTALL + '\n' + row() + '\n' + row(),
                     INSTALL + '\n' + row() + '\n' + TAG + 'overflow limit=2048', row()):
            self.assertFalse(report(text)['complete'])

    def test_reload_allocations_are_explicit_generations(self):
        r = report(INSTALL + '\n' + row() + '\n' + row(2, texture='400000'))
        self.assertTrue(r['complete'])
        self.assertEqual(len(r['mainGenerations']), 2)


if __name__ == '__main__':
    unittest.main()
