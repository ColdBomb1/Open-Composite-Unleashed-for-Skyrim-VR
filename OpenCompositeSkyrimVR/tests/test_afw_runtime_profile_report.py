import unittest
from afw_runtime_profile_report import report,STAGES

def fixture():
    inp='AFW RuntimeEye V1 ready=1 profile=1 isolation=0 preparation=1 warp=1 build=V61\n'
    back=''
    for eye in (0,1):
        seq=eye+1
        inp+=f'AFW RuntimeEye sample seq={seq} eye={eye} mono=200 confirmed=200 sceneMono=200 sceneConfirmed=200 stateFailures=0 restored=true policy=true\n'
        back+=f'AFW RuntimeGPU frame seq={seq} eye={eye} valid=1 markers=25 playerMs=5 renderMs=6 totalMs={len(STAGES)} complete={eye} build=V61\n'
        for stage in STAGES:
            calls={'cache':2,'history_kernel':2,'current_eye':1,'temporal_eye':1,'output':1}.get(stage,0)
            back+=f'AFW RuntimeGPU stage seq={seq} eye={eye} stage={stage} exclusiveMs=1 inclusiveMs=1 calls={calls}\n'
    return inp,back

class RuntimeReportTests(unittest.TestCase):
    def test_complete(self):
        r=report(*fixture(),minimum=1);self.assertTrue(r['validProfile'],r);self.assertNotIn('savingPercent',r)
    def test_missing_stage(self):
        a,b=fixture();self.assertFalse(report(a,b.replace('stage=output','stage=missing'),minimum=1)['validProfile'])
    def test_eye_quota(self):self.assertFalse(report(*fixture())['validProfile'])
    def test_incomplete_pipeline(self):
        a,b=fixture();self.assertFalse(report(a,b.replace('calls=2','calls=1'),minimum=1)['validProfile'])
    def test_sum(self):
        a,b=fixture();self.assertFalse(report(a,b.replace(f'totalMs={len(STAGES)}','totalMs=99'),minimum=1)['validProfile'])
    def test_wrong_mode(self):
        a,b=fixture();self.assertFalse(report(a.replace('isolation=0','isolation=1'),b,minimum=1)['validProfile'])
    def test_restore(self):
        a,b=fixture();self.assertFalse(report(a.replace('restored=true','restored=false'),b,minimum=1)['validProfile'])
    def test_unconfirmed(self):
        a,b=fixture();self.assertFalse(report(a.replace('sceneConfirmed=200','sceneConfirmed=0'),b,minimum=1)['validProfile'])
    def test_duplicate(self):
        a,b=fixture();self.assertFalse(report(a,b+b,minimum=1)['validProfile'])
    def test_rejected_sample_not_performance(self):
        a,b=fixture();b+='AFW RuntimeGPU frame seq=3 eye=0 valid=0 reason=state_or_identity markers=2 playerMs=0 renderMs=0 totalMs=0 complete=0 build=V61\n'
        r=report(a,b,minimum=1);self.assertTrue(r['validProfile'],r);self.assertEqual(r['validFrames'],2);self.assertEqual(r['rejectedFrames'],{'state_or_identity':1})
    def test_build_identity(self):
        r=report(*fixture(),minimum=1);self.assertEqual(r['version'],'V61')
        a,b=fixture();self.assertFalse(report(a,b.replace('build=V61','build=V60',1),minimum=1)['validProfile'])
    def test_missing_build_identity(self):
        a,b=fixture();self.assertFalse(report(a.replace('build=V61',''),b,minimum=1)['validProfile'])
if __name__=='__main__':unittest.main()
