import copy
import unittest
from afw_native_water_sampling import accept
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


if __name__=='__main__':unittest.main()
