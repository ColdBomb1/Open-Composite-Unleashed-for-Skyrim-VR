import unittest
from unittest.mock import patch
from recover_afw_v85_native_frames import recover


class RecoveryTests(unittest.TestCase):
    def fixture(self):
        a='''AFW PostFrame V85 id=1 seq=0 eye=2 events=3
AFW PostFrame V85 id=2 seq=200 eye=1 events=3
AFW PostFrame V85 id=3 seq=0 eye=2 events=3
AFW PostLedger V85 frames=3 failures=2 complete=1
'''
        b='''AFW Work frame seq=100 eye=0 mode=native phase=0
AFW Work frame seq=200 eye=1 mode=afw phase=1
AFW Work frame seq=300 eye=0 mode=native phase=3
'''
        return a,b
    def reports(self,valid=True):
        return [dict(validInventory=False,invalidReasons=['invalid/duplicate frame'],drawCosts=dict(validAttribution=True),copyCosts=dict(validAttribution=True)),
                dict(validInventory=valid,invalidReasons=[] if valid else ['trace mismatch'])]
    def run_recovery(self,a,b,valid=True):
        with patch('recover_afw_v85_native_frames.report',side_effect=self.reports(valid)) as p:
            r=recover(a,b);self.assertIn('seq=100 eye=0',p.call_args_list[1].args[0]);return r
    def test_exact_gap(self):
        a,b=self.fixture();r=self.run_recovery(a,b);self.assertEqual(r['recovery']['rawFailureCount'],2);self.assertIn('seq=0 eye=2',a)
    def test_extra_failures(self):
        a,b=self.fixture()
        with self.assertRaisesRegex(ValueError,'unexplained'):self.run_recovery(a.replace('failures=2','failures=3'),b)
    def test_missing_backend(self):
        a,b=self.fixture()
        with self.assertRaisesRegex(ValueError,'incomplete'):self.run_recovery(a,b.rsplit('AFW Work frame',1)[0])
    def test_wrong_anchor(self):
        a,b=self.fixture()
        with self.assertRaisesRegex(ValueError,'anchor'):self.run_recovery(a.replace('seq=200','seq=201'),b)
    def test_afw_missing(self):
        a,b=self.fixture()
        with self.assertRaisesRegex(ValueError,'unbound'):self.run_recovery(a,b.replace('mode=native phase=0','mode=afw phase=1'))
    def test_event_validation_cannot_be_bypassed(self):
        a,b=self.fixture()
        with self.assertRaisesRegex(ValueError,'event checks'):self.run_recovery(a,b,False)


if __name__=='__main__':unittest.main()
