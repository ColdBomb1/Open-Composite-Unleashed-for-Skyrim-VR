import copy
import unittest
from afw_native_water_raster import water_acceptance


class WaterAcceptance(unittest.TestCase):
    def setUp(self):
        self.frames=[dict(report=dict(
            nativeWaterRaster=dict(draws=4,nativeColorSeeds=0),
            waterMaterials=dict(draws=2,filteredCoverage=[dict(eye=e,certified=True) for e in range(2)]),
            failures={},fullscreenDraws=17)) for _ in range(2)]

    def test_complete(self):
        self.assertTrue(water_acceptance(self.frames))

    def test_missing_frame(self):
        self.assertFalse(water_acceptance(self.frames[:1]))

    def test_missing_eye(self):
        self.frames[1]['report']['waterMaterials']['filteredCoverage'][1]['eye']=0
        self.assertFalse(water_acceptance(self.frames))

    def test_failed_coverage(self):
        self.frames[0]['report']['waterMaterials']['filteredCoverage'][1]['certified']=False
        self.assertFalse(water_acceptance(self.frames))

    def test_incomplete_pipeline_or_ownership(self):
        for key,value in [('fullscreenDraws',16),('failures',{'water':1})]:
            frames=copy.deepcopy(self.frames);frames[0]['report'][key]=value
            self.assertFalse(water_acceptance(frames))
        for key,value in [('draws',2),('nativeColorSeeds',1)]:
            frames=copy.deepcopy(self.frames);frames[0]['report']['nativeWaterRaster'][key]=value
            self.assertFalse(water_acceptance(frames))


if __name__=='__main__':
    unittest.main()
