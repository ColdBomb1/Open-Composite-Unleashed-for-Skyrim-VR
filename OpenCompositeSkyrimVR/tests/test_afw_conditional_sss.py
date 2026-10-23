import copy
import unittest
from collections import Counter
from afw_conditional_sss import accept_compute


class ConditionalComputeAcceptance(unittest.TestCase):
    def setUp(self):
        self.expected={('run',f):Counter(deferred_composite=1) for f in (1,2)}
        self.events=[('run',dict(frame=f,event='connected_compute',kernel='deferred_composite',
            success=True,mainInputOrigin='owned_raster',nativeSeedTargets=[],motionCoverageComplete=True,
            results=[dict(output=o,eye=e,available=True,comparison=dict(changedBytes=0))
                     for o in range(3) for e in range(2)])) for f in (1,2)]
    def result(self):return accept_compute(self.expected,self.events)['complete']
    def test_direct(self):self.assertTrue(self.result())
    def test_with_sss(self):
        for key in self.expected:self.expected[key]['burley_sss']=1
        for _,r in self.events:r['mainInputOrigin']='burley_sss'
        self.events.extend(('run',dict(frame=f,event='connected_compute',kernel='burley_sss',success=True)) for f in (1,2))
        self.assertTrue(self.result())
    def test_missing(self):self.events.pop();self.assertFalse(self.result())
    def test_duplicate(self):self.events.append(copy.deepcopy(self.events[0]));self.assertFalse(self.result())
    def test_wrong_origin(self):self.events[0][1]['mainInputOrigin']='burley_sss';self.assertFalse(self.result())
    def test_native_main(self):self.events[0][1]['nativeSeedTargets']=[1];self.assertFalse(self.result())
    def test_bad_mask(self):self.events[0][1]['results'][2]['comparison']['changedBytes']=1;self.assertFalse(self.result())
    def test_motion_holes(self):self.events[0][1]['motionCoverageComplete']=False;self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
