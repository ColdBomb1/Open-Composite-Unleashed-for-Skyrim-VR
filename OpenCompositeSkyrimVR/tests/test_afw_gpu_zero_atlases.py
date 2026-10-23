import copy
import unittest
from afw_gpu_zero_atlases import zero_evidence


class ZeroEvidence(unittest.TestCase):
    def setUp(self):
        part=dict(gpuImages=3,gpuBytes=1024,cpuImages=1,cpuBytes=128,policy='private_color_gpu_zero_depth_and_unsupported_cpu')
        zero={k:copy.deepcopy(part) for k in ('materials','waterMasks','ui','forward')}
        zero['screen']={k:copy.deepcopy(part) for k in ('reflection','terminal','hdr','volumetric','water')}
        self.rows=[dict(event='frame_end',frame=i,colorFrame=True,zeroInitialization=copy.deepcopy(zero)) for i in range(12)]
    def test_complete(self):self.assertTrue(zero_evidence(self.rows)['complete'])
    def test_missing_duplicate_frame(self):
        self.assertFalse(zero_evidence(self.rows[:-1])['complete'])
        self.rows[-1]['frame']=0;self.assertFalse(zero_evidence(self.rows)['complete'])
    def test_missing_report(self):
        del self.rows[-1]['zeroInitialization']['screen']['water'];self.assertFalse(zero_evidence(self.rows)['complete'])
    def test_negative_or_inconsistent_counts(self):
        for key,value in [('gpuBytes',-1),('gpuImages',0),('cpuImages',False)]:
            rows=copy.deepcopy(self.rows);rows[-1]['zeroInitialization']['materials'][key]=value
            self.assertFalse(zero_evidence(rows)['complete'])
    def test_both_material_and_screen_must_use_gpu(self):
        for names in [('materials','waterMasks','ui','forward'),('reflection','terminal','hdr','volumetric','water')]:
            rows=copy.deepcopy(self.rows);zero=rows[-1]['zeroInitialization']
            for name in names:
                part=zero.get(name,zero['screen'].get(name));part['gpuImages']=part['gpuBytes']=0
            self.assertFalse(zero_evidence(rows)['complete'])
    def test_no_performance_claim(self):self.assertFalse(zero_evidence(self.rows)['performanceMeasured'])


if __name__=='__main__':unittest.main()
