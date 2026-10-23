import unittest
from afw_gpu_stream_replay import evidence

class Evidence(unittest.TestCase):
    def setUp(self):
        self.rows=[dict(producer=p,complete=True,failure='',draws=100,gpuMs=[8-p*3.0]*9,medianGpuMs=8-p*3.0,
            snapshotTrafficTimed=False,cpuCaptureTimed=False,productionPerformanceMeasured=False,retainedSharedNativeWorkIncluded=not p,
            cpuUploadCostIncluded=False,outputs=[dict(available=True,changedPixels=0,width=64 if p else 128,height=32)]*(2 if p else 1),
            resourceLimit=1000,resourceBytes=900,automaticResourceBudget=True,streamReplayPolicy='owned_explicit_offsets',streamDraws=3 if p else 0) for p in (False,True)]
    def test_complete(self):self.assertTrue(evidence(self.rows,(128,32))['complete'])
    def test_old_failure_cannot_be_promoted(self):
        self.rows[0].update(complete=False,failure='resource_budget');self.assertFalse(evidence(self.rows)['complete'])
    def test_budget_exceeded(self):
        self.rows[0]['resourceBytes']=1001;self.assertNotIn('headroomBeforeRetainedWorkMs',evidence(self.rows))
    def test_streams_missing(self):
        self.rows[1]['streamDraws']=0;self.assertFalse(evidence(self.rows)['complete'])
    def test_untracked_stream_policy(self):
        self.rows[1]['streamReplayPolicy']='unknown';self.assertFalse(evidence(self.rows)['complete'])

if __name__=='__main__':unittest.main()
