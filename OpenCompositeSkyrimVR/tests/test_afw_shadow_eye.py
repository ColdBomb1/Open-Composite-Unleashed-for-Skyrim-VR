import unittest
from afw_shadow_eye_report import shadow_validation
from afw_render_isolation_report import isolation_report
from test_afw_render_isolation_report import INPUT, backend
from test_afw_engine_eye_report import fixture


def receipts(trace=False):
    rows=['AFW ShadowEye V1 requested=1 ready=true']
    frames={}
    for phase in range(4):
        for eye in range(2):
            for _ in range(6):
                seq=len(frames)+1
                frames[seq]={'phase':str(phase),'eye':str(eye)}
                candidate=phase in (1,2)
                rows.append(f'AFW ShadowEye sample seq={seq} phase={phase} eye={eye} attempt=0 trace={str(trace).lower()} '
                            f'candidate={str(candidate).lower()} ready=true taggedCS=2 seen=2 qualified=2 skipped={int(candidate)} '
                            'rejected=0 syncFallback=0 left=1 right=1')
    return '\n'.join(rows),frames


class ShadowTests(unittest.TestCase):
    def test_legacy(self):self.assertIsNone(shadow_validation(fixture()))
    def test_valid(self):
        log,_=receipts()
        self.assertTrue(shadow_validation(log)['valid'])
        self.assertTrue(isolation_report(INPUT+fixture()+'\n'+log,backend())['validComparison'])
    def test_missing_eye_invalidates_benchmark(self):
        log,_=receipts()
        r=isolation_report(INPUT+fixture()+'\n'+log.replace('eye=1','eye=0'),backend())
        self.assertFalse(r['validComparison']);self.assertIsNone(r['comparison'])
    def test_fail_closed(self):
        log,_=receipts()
        for old,new in [('ready=true','ready=false'),('skipped=1','skipped=0'),('skipped=0','skipped=1'),
                        ('rejected=0','rejected=1'),('syncFallback=0','syncFallback=1'),('right=1','right=0'),
                        ('taggedCS=2','taggedCS=1'),('seen=2','seen=3'),('candidate=true','candidate=false')]:
            with self.subTest(new=new):self.assertFalse(shadow_validation(log.replace(old,new))['valid'])
    def test_restart(self):self.assertFalse(shadow_validation(receipts()[0]+'\nAFW EngineEye profile restart attempt=1')['valid'])
    def test_traces_require_exact_receipts(self):
        log,frames=receipts(True)
        self.assertTrue(shadow_validation(log,True,frames,0)['valid'])
        self.assertFalse(shadow_validation(log,True,frames,1)['valid'])
        self.assertFalse(shadow_validation(log+'\n'+log.splitlines()[1],True,frames,0)['valid'])
        frames[1]['eye']='1'
        self.assertFalse(shadow_validation(log,True,frames,0)['valid'])
    def test_policy_loss_persists(self):self.assertFalse(shadow_validation('AFW DeferredEye policy lost\n'+receipts()[0])['valid'])


if __name__=='__main__':unittest.main()
