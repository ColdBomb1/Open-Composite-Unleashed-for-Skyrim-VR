import unittest
from afw_shared_depth_snapshots import accept_snapshots


class SnapshotAcceptance(unittest.TestCase):
    def setUp(self):
        self.atlas=dict(complete=True,frames=[dict(run='run',frame=f,roles={'material':dict(
            expected=dict(targets={1:dict(width=8,height=4)}))}) for f in (1,2)])
        self.events=[('run',dict(event='native_coordinate_depth_end',frame=f,report=dict(materialDepthInputs=dict(
            allocatedSnapshots=3,sharedSnapshots=3,physicalImages=3,allocationBytes=384,textureCopies=5,copiedBytes=640,
            copyEvents=4,rootRefreshes=1,failure='',nativeDepthImports=0,pendingCopies=0,snapshots=3)))) for f in (1,2)]
    def report(self):return self.events[0][1]['report']['materialDepthInputs']
    def result(self,depth=True):return accept_snapshots(self.atlas,depth,self.events)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_bad_pixels(self):self.atlas['complete']=False;self.assertFalse(self.result())
    def test_bad_depth(self):self.assertFalse(self.result(False))
    def test_double_images(self):self.report()['physicalImages']=6;self.assertFalse(self.result())
    def test_extra_copy(self):self.report()['textureCopies']=6;self.assertFalse(self.result())
    def test_bad_bytes(self):self.report()['copiedBytes']=641;self.assertFalse(self.result())
    def test_duplicate_report(self):self.events.append(self.events[0]);self.assertFalse(self.result())
    def test_native_import(self):self.report()['nativeDepthImports']=1;self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
