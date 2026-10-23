import unittest
from afw_partial_water_revision import accept_water


class PartialWaterAcceptance(unittest.TestCase):
    def setUp(self):
        self.cache=dict(complete=True,frames=[dict(run='run',frame=f) for f in (1,2)])
        self.events=[('run',dict(event='depth_stream_end',frame=f,report=dict(
            waterMaterials=dict(enabled=True,failed=False,draws=3,blendConnected=True,blendSourceConnected=True,
                filteredCoverage=[dict(eye=e,available=True,certified=True,undefinedFilteredSamples=0,fullImageValidity=False)
                                  for e in (0,1)]),nativeWaterRaster=dict(draws=6,nativeColorSeeds=0)))) for f in (1,2)]
    def result(self):return accept_water(self.cache,self.events)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_failed_cache(self):self.cache['complete']=False;self.assertFalse(self.result())
    def test_missing_frame(self):self.events.pop();self.assertFalse(self.result())
    def test_undefined_pixels(self):
        self.events[0][1]['report']['waterMaterials']['filteredCoverage'][0]['undefinedFilteredSamples']=1
        self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
