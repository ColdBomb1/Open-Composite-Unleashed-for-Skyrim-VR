import copy
import unittest
from afw_native_water_mask import MASK_PS,mask_acceptance


class MaskAcceptance(unittest.TestCase):
    def setUp(self):
        self.expected={('test',f):3 for f in (10,11)}
        self.owners={k:dict(delegatedDraws=3,report=dict(draws=3,nativeColorSeeds=0,failure='',consumerFlushes=2)) for k in self.expected}
        self.depths={k:dict(waterMaskDraws=3,waterMaskPrograms={MASK_PS:3}) for k in self.expected}
        self.streams={k:dict(report=dict(nativeWaterRaster=dict(draws=4,nativeColorSeeds=0),
            waterMaterials=dict(draws=2,filteredCoverage=[dict(eye=e,certified=True) for e in range(2)]),
            failures={},fullscreenDraws=17,auxiliaryColorCount=2)) for k in self.expected}

    def result(self):return mask_acceptance(self.expected,self.owners,self.depths,self.streams)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_missing_frame(self):
        self.depths.pop(('test',11));self.assertFalse(self.result())
    def test_wrong_draw_count(self):
        self.owners[('test',10)]['delegatedDraws']=2;self.assertFalse(self.result())
    def test_native_color_seed(self):
        self.owners[('test',10)]['report']['nativeColorSeeds']=1;self.assertFalse(self.result())
    def test_wrong_program(self):
        self.depths[('test',10)]['waterMaskPrograms']={'other':3};self.assertFalse(self.result())
    def test_no_committed_output(self):
        self.owners[('test',10)]['report']['consumerFlushes']=0;self.assertFalse(self.result())
    def test_remaining_coverage_hole(self):
        self.streams[('test',10)]['report']['waterMaterials']['filteredCoverage'][1]['certified']=False
        self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
