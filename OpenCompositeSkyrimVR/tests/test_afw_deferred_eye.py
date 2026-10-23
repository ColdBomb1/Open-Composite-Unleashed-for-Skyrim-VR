import unittest
from afw_render_isolation_report import deferred_validation, isolation_report
from test_afw_render_isolation_report import INPUT, backend
from test_afw_engine_eye_report import fixture
from patch_afw_deferred_eye import patch, ENTRY


def receipts():
    lines = ['AFW DeferredEye V1 requested=1 ready=true']
    for phase in range(4):
        for eye in range(2):
            for _ in range(6):
                reduced = int(phase in (1, 2))
                lines.append(f'AFW DeferredEye sample phase={phase} eye={eye} trace=false ready=true '
                             f'taggedCS=2 seen=1 qualified=1 reduced={reduced} rejected=0 nativeGroups=100 '
                             f'issuedGroups={50 if reduced else 100}')
    return '\n'.join(lines)


class DeferredEyeTests(unittest.TestCase):
    def test_legacy_unaffected(self):
        self.assertIsNone(deferred_validation(fixture()))

    def test_complete_receipts(self):
        self.assertTrue(deferred_validation(receipts())['valid'])
        self.assertTrue(isolation_report(INPUT+fixture()+'\n'+receipts(), backend())['validComparison'])

    def test_no_qualified_shader_invalidates_gpu_comparison(self):
        log = INPUT+fixture()+'\n'+receipts().replace('qualified=1', 'qualified=0')
        report = isolation_report(log, backend())
        self.assertFalse(report['validComparison'])
        self.assertIsNone(report['comparison'])

    def test_baseline_change(self):
        self.assertFalse(deferred_validation(receipts().replace('issuedGroups=100', 'issuedGroups=50'))['valid'])

    def test_no_actual_reduction(self):
        self.assertFalse(deferred_validation(receipts().replace('issuedGroups=50', 'issuedGroups=100'))['valid'])

    def test_lost_policy_fatal_across_restart(self):
        self.assertFalse(deferred_validation('AFW DeferredEye policy lost\nAFW EngineEye profile restart attempt=2\n'+receipts())['valid'])

    def test_traces_cannot_fill_missing_primary_receipts(self):
        self.assertFalse(deferred_validation(receipts().replace('trace=false', 'trace=true'))['valid'])

    def test_patch_preserves_pixel_body(self):
        body = '\n    MainRW[dispatchID.xy] += 1;\n}\n'
        self.assertIn('void AFWDeferredPixel(uint3 dispatchID) {'+body, patch(ENTRY+body))
        with self.assertRaises(ValueError):
            patch(patch(ENTRY+body))
        with self.assertRaises(ValueError):
            patch('groupshared float value;\n'+ENTRY+body)


if __name__ == '__main__':
    unittest.main()
