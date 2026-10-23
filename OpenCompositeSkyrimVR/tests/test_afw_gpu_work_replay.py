import copy
import unittest
from afw_gpu_work_replay import evidence

class Evidence(unittest.TestCase):
    def setUp(self):
        self.rows=[dict(producer=p,complete=True,failure='',draws=100,gpuMs=[8-p*3.0]*9,medianGpuMs=8-p*3.0,
            snapshotTrafficTimed=False,cpuCaptureTimed=False,productionPerformanceMeasured=False,retainedSharedNativeWorkIncluded=not p,
            cpuUploadCostIncluded=False,outputs=[dict(available=True,changedPixels=0,width=64 if p else 128,height=32)]*(2 if p else 1)) for p in (False,True)]
    def test_complete(self):self.assertTrue(evidence(self.rows)['complete'])
    def test_missing_or_duplicate(self):
        self.assertFalse(evidence(self.rows[:1])['complete']);self.assertFalse(evidence(self.rows+[self.rows[0]])['complete'])
    def test_bad_pixels_no_estimate(self):
        self.rows[1]['outputs'][0]['changedPixels']=1;self.assertNotIn('headroomBeforeRetainedWorkMs',evidence(self.rows))
    def test_bad_clock(self):
        self.rows[1]['gpuMs'][0]=float('nan');self.assertFalse(evidence(self.rows)['complete'])
    def test_bad_median(self):
        for median in (float('nan'),None,True,4.0):
            self.rows[1]['medianGpuMs']=median;self.assertFalse(evidence(self.rows)['complete'])
    def test_same_configured_eye_extent(self):
        self.assertTrue(evidence(self.rows,(128,32))['complete'])
        self.rows[1]['outputs'][0]['width']=32
        self.assertFalse(evidence(self.rows,(128,32))['complete'])
    def test_excluded_costs_are_explicit(self):
        self.rows[1].pop('cpuUploadCostIncluded');self.assertFalse(evidence(self.rows)['complete'])
    def test_no_net_claim(self):
        r=evidence(self.rows);self.assertFalse(r['productionPerformanceMeasured']);self.assertEqual(r['headroomBeforeRetainedWorkMs'],3)
    def test_incomplete_replay(self):
        self.rows[0].update(complete=False,failure='resource_budget');self.assertFalse(evidence(self.rows)['complete'])

if __name__=='__main__':unittest.main()
