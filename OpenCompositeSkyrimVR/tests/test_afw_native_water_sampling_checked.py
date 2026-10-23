import copy
import unittest
from afw_native_water_sampling_checked import accept,accept_partial_water
from test_afw_native_water_controls import fixture


def setup():
    rows,expected=fixture();instances={k:6 for k in expected}
    for _,r in rows:
        r['producer']=dict(enabled=True,cameraInstances=6,report=dict(failure='',diagnostic=False,oneCameraPerDraw=True,
            referenceUsedByProduction=False,nativeColorSeeds=0,depthCopies=0,readbackBytes=0,allocatedBytes=100,memoryBudget=200),
            stages=[dict(stage=s['stage'],draws=s['draws'],programs=s['programs'],exports=1,cameraDraws=2*s['draws'],referenceDraws=0) for s in r['results']])
    return dict(complete=True,exact=True),rows,expected,instances


class NativeWaterSampling(unittest.TestCase):
    def run_case(self,change=None):
        a,r,e,i=setup()
        if change:change(a,r,e,i)
        return accept(a,r,e,i)
    def test_exact_and_one_camera(self):self.assertTrue(self.run_case()['complete'])
    def test_pixel_mismatch(self):self.assertFalse(self.run_case(lambda a,r,e,i:a.update(exact=False))['complete'])
    def test_wrong_instance_count(self):self.assertFalse(self.run_case(lambda a,r,e,i:r[0][1]['producer'].update(cameraInstances=12))['complete'])
    def test_reference_routing(self):self.assertFalse(self.run_case(lambda a,r,e,i:r[0][1]['producer']['report'].update(diagnostic=True))['complete'])
    def test_extra_export(self):self.assertFalse(self.run_case(lambda a,r,e,i:r[0][1]['producer']['stages'][0].update(exports=3))['complete'])
    def test_wrong_program(self):self.assertFalse(self.run_case(lambda a,r,e,i:r[0][1]['producer']['stages'][0].update(programs={'wrong':3}))['complete'])
    def test_duplicate(self):self.assertFalse(self.run_case(lambda a,r,e,i:r.append(copy.deepcopy(r[0])))['complete'])
    def partial(self,change=None):
        _,rows,e,_=setup();out=[]
        for run,r in rows:
            report=dict(waterMaterials=dict(enabled=True,failed=False,draws=3,blendConnected=True,blendSourceConnected=True,
                filteredCoverage=[dict(eye=i,available=True,certified=True,undefinedFilteredSamples=0,fullImageValidity=False) for i in (0,1)]),
                nativeWaterSampling=r['producer'],nativeWaterRaster=dict(draws=0),failures={},fullscreenDraws=17)
            out.append((run,dict(event='depth_stream_end',frame=r['frame'],report=report)))
        if change:change(out)
        return accept_partial_water(dict(complete=True,frames=[dict(run=k[0],frame=k[1]) for k in e]),out)
    def test_partial_new_producer(self):self.assertTrue(self.partial()['complete'])
    def test_partial_old_draws_not_normalized(self):
        self.assertFalse(self.partial(lambda r:r[0][1]['report']['nativeWaterRaster'].update(draws=6))['complete'])
    def test_partial_coverage_not_relaxed(self):
        self.assertFalse(self.partial(lambda r:r[0][1]['report']['waterMaterials']['filteredCoverage'][0].update(fullImageValidity=True))['complete'])


if __name__=='__main__':unittest.main()
