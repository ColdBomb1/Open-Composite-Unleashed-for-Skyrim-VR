import copy
import unittest
from afw_gpu_depth_init import POLICY,depth_evidence


class DepthEvidence(unittest.TestCase):
    def setUp(self):
        part=dict(gpuImages=3,gpuBytes=1024,cpuImages=0,cpuBytes=0,depthGpuImages=1,depthBridgeImages=1,
            depthBridgeBytes=128,fullyOverwrittenImages=2,fullyOverwrittenBytes=512,peakScratchBytes=128,policy=POLICY)
        zero={k:copy.deepcopy(part) for k in ('materials','waterMasks','ui','forward')}
        zero['screen']={k:copy.deepcopy(part) for k in ('reflection','terminal','hdr','volumetric','water')}
        self.rows=[dict(event='frame_end',frame=i,colorFrame=True,zeroInitialization=copy.deepcopy(zero)) for i in range(12)]
    def test_complete(self):self.assertTrue(depth_evidence(self.rows)['complete'])
    def test_missing_and_duplicate_frame(self):
        self.assertFalse(depth_evidence(self.rows[:-1])['complete'])
        self.rows[-1]['frame']=0;self.assertFalse(depth_evidence(self.rows)['complete'])
    def test_missing_or_invalid_counts(self):
        for key,value in [('depthGpuImages',4),('peakScratchBytes',1536*1024*1024+1),('fullyOverwrittenBytes',0),('policy','old')]:
            rows=copy.deepcopy(self.rows);rows[-1]['zeroInitialization']['screen']['water'][key]=value
            self.assertFalse(depth_evidence(rows)['complete'])
    def test_cpu_upload_did_not_disappear(self):
        self.rows[-1]['zeroInitialization']['screen']['reflection'].update(cpuImages=1,cpuBytes=128)
        self.assertFalse(depth_evidence(self.rows)['complete'])
    def test_no_redundant_init_eliminated(self):
        for part in self.rows[-1]['zeroInitialization']['screen'].values():part.update(fullyOverwrittenImages=0,fullyOverwrittenBytes=0)
        self.assertFalse(depth_evidence(self.rows)['complete'])
    def test_no_new_gpu_claim(self):self.assertFalse(depth_evidence(self.rows)['performanceMeasured'])


if __name__=='__main__':unittest.main()
