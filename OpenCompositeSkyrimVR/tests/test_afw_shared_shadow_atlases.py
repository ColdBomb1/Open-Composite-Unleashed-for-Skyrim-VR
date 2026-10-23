import unittest
from afw_shared_shadow_atlases import accept_shadows


class ShadowAtlasAcceptance(unittest.TestCase):
    def setUp(self):
        self.atlas=dict(complete=True,frames=[dict(run='run',frame=f) for f in (1,2)])
        self.events=[];self.expected={}
        for f in (1,2):
            self.expected['run',f]={'mask':dict(bytes=128,clears=1,draws=2),'screen':dict(bytes=32,clears=1,dispatches=[1,1])}
            for role,event in (('mask','native_shadow_mask_end'),('screen','native_screen_shadows_end')):
                report=dict(sharedAtlas=True,failure='',nativeColorSeeds=0,physicalImages=1,
                    allocationBytes=128 if role=='mask' else 32,clears=1,clearCalls=1,draws=2,dispatches=[1,1])
                self.events.append(('run',dict(event=event,frame=f,report=report,readbackBudgetAvailable=True,
                    results=[dict(eye=e,comparison=dict(available=True,changedBytes=0)) for e in (0,1)])))
            for eye in (0,1):
                self.events.append(('run',dict(event='native_screen_shadow_audit',frame=f,eye=eye,ordinal=0,repeats=True,
                    depth=dict(available=True,changedBytes=0),repeatA_vs_repeatB=dict(available=True),native_vs_repeatA=dict(available=True))))
    def result(self,pipeline=True):return accept_shadows(self.atlas,pipeline,self.events,self.expected)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_failed_pipeline(self):self.assertFalse(self.result(False))
    def test_duplicate(self):self.events.append(self.events[0]);self.assertFalse(self.result())
    def test_double_image(self):self.events[0][1]['report']['physicalImages']=2;self.assertFalse(self.result())
    def test_extra_clear(self):self.events[0][1]['report']['clearCalls']=2;self.assertFalse(self.result())
    def test_bad_bytes(self):self.events[0][1]['report']['allocationBytes']=256;self.assertFalse(self.result())
    def test_mask_pixel_mismatch(self):self.events[0][1]['results'][0]['comparison']['changedBytes']=1;self.assertFalse(self.result())
    def test_missing_dispatch(self):self.events[1][1]['report']['dispatches']=[1,0];self.assertFalse(self.result())
    def test_wrong_depth(self):self.events[2][1]['depth']['changedBytes']=1;self.assertFalse(self.result())
    def test_screen_variation_is_reported(self):
        self.events[1][1]['results'][0]['comparison']['changedBytes']=7
        self.assertTrue(self.result())


if __name__=='__main__':unittest.main()
