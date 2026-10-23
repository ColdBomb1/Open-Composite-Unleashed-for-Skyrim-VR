import copy
import unittest
from afw_native_water_mask import MASK_PS
from afw_world_water_selection import mask_acceptance,select_world_water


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

    def world_result(self,events):
        geometry=dict(complete=True,expected=[dict(run=k[0],frame=k[1]) for k in self.expected])
        return select_world_water(events,geometry)

    def world_events(self):
        return [dict(run=k[0],frame=k[1],**v) for k,v in self.streams.items()]

    def test_menu_frames_do_not_count_as_world_frames(self):
        events=self.world_events()+[dict(run='test',frame=2,report=dict(nativeWaterRaster=dict(draws=0)))]
        result=self.world_result(events)
        self.assertTrue(result['complete'])
        self.assertEqual(result['excludedNonWorldFrames'],[dict(run='test',frame=2)])

    def test_duplicate_world_frame_rejected(self):
        events=self.world_events();self.assertFalse(self.world_result(events+[events[0]])['complete'])

    def test_missing_world_frame_rejected(self):
        self.assertFalse(self.world_result(self.world_events()[:1])['complete'])

    def test_unexpected_water_frame_rejected(self):
        events=self.world_events();extra=copy.deepcopy(events[0]);extra['frame']=99
        self.assertFalse(self.world_result(events+[extra])['complete'])


if __name__=='__main__':unittest.main()
