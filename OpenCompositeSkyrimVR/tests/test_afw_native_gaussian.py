import copy
import unittest
from afw_native_gaussian import accept,PROGRAMS
from test_afw_native_reflection_batch import fixture as raster_fixture


def fixture():
    prior,rows,expected=raster_fixture()
    for run,row in rows:
        for name,e in expected[run,row['frame']].items():
            if PROGRAMS[name][2]:
                row['producer']['stages'].append(dict(stage=name,draws=0,cameraDraws=0,referenceDraws=0,dispatches=1,
                    cameraDispatches=2,referenceDispatches=0,exports=1,programs=e['programs']))
    return prior,rows,expected


class NativeGaussian(unittest.TestCase):
    def case(self,change=None):
        p,r,e=fixture()
        if change:change(p,r,e)
        return accept(p,r,e)
    def test_exact(self):self.assertTrue(self.case()['complete'])
    def test_missing_frame(self):self.assertFalse(self.case(lambda p,r,e:r.pop())['complete'])
    def test_duplicate(self):self.assertFalse(self.case(lambda p,r,e:r.append(copy.deepcopy(r[0])))['complete'])
    def test_blur_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][2]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_raster_mismatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['results'][0]['results'][0]['comparison'].update(changedBytes=1))['complete'])
    def test_extra_dispatch(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][2].update(cameraDispatches=3))['complete'])
    def test_wrong_program(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][2].update(programs={'bad':1}))['complete'])
    def test_wrong_export(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['stages'][2].update(exports=2))['complete'])
    def test_reference_feed(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['producer']['report'].update(referenceUsedByProduction=True))['complete'])
    def test_readback(self):self.assertFalse(self.case(lambda p,r,e:r[0][1]['report'].update(readbackBytes=2559))['complete'])


if __name__=='__main__':unittest.main()
