import unittest
from afw_render_isolation_report import burley_validation, isolation_report
from test_afw_render_isolation_report import INPUT, backend
from test_afw_engine_eye_report import fixture
from patch_afw_burley_eye import patch_entry, patch_boundary, ENTRY, CLAMP


def receipts():
    lines=['AFW BurleyEye V1 requested=1 ready=true']
    for phase in range(4):
        for eye in range(2):
            for _ in range(6):
                reduced=int(phase in (1,2))
                lines.append(f'AFW BurleyEye sample phase={phase} eye={eye} trace=false ready=true taggedCS=1 '
                             f'seen=1 qualified=1 rejected=0 reduced={reduced} nativeGroups=100 issuedGroups={50 if reduced else 100}')
    return '\n'.join(lines)


class BurleyTests(unittest.TestCase):
    def test_legacy(self):
        self.assertIsNone(burley_validation(fixture()))

    def test_valid(self):
        self.assertTrue(burley_validation(receipts())['valid'])
        self.assertTrue(isolation_report(INPUT+fixture()+'\n'+receipts(),backend())['validComparison'])

    def test_missing_eye_invalidates_comparison(self):
        r=isolation_report(INPUT+fixture()+'\n'+receipts().replace('eye=1','eye=0'),backend())
        self.assertFalse(r['validComparison']);self.assertIsNone(r['comparison'])

    def test_rejected_receipt(self):
        self.assertFalse(burley_validation(receipts().replace('rejected=0','rejected=1'))['valid'])

    def test_reduction_required(self):
        self.assertFalse(burley_validation(receipts().replace('issuedGroups=50','issuedGroups=100'))['valid'])

    def test_native_baseline_unchanged(self):
        self.assertFalse(burley_validation(receipts().replace('issuedGroups=100','issuedGroups=50'))['valid'])

    def test_no_sss_frame_is_legal_but_does_not_count_as_qualification(self):
        line='\nAFW BurleyEye sample phase=1 eye=0 trace=false ready=true taggedCS=1 seen=0 qualified=0 rejected=0 reduced=0 nativeGroups=0 issuedGroups=0'
        self.assertTrue(burley_validation(receipts()+line)['valid'])
        self.assertFalse(burley_validation('AFW BurleyEye V1 requested=1 ready=true'+line*40)['valid'])

    def test_previous_attempts_do_not_fill_coverage(self):
        self.assertFalse(burley_validation(receipts()+'\nAFW EngineEye profile restart attempt=2')['valid'])

    def test_policy_loss_survives_restart(self):
        self.assertFalse(burley_validation('AFW DeferredEye policy lost\nAFW EngineEye profile restart attempt=2\n'+receipts())['valid'])

    def test_patch_anchors_and_nonburley_preserved(self):
        body='\nSSSRW[DTid.xy]=ColorTexture[DTid.xy];\n}'
        patched=patch_entry(ENTRY+body)
        self.assertIn('#else\n'+ENTRY+'\n#endif'+body,patched)
        self.assertIn('SSSRW[partner] = ColorTexture[partner]',patched)
        with self.assertRaises(ValueError):patch_entry(patched)
        fixed=patch_boundary(CLAMP)
        self.assertIn('halfWidth - 1u',fixed)
        with self.assertRaises(ValueError):patch_boundary(fixed)


if __name__=='__main__':unittest.main()
