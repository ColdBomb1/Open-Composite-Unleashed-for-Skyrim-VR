import unittest
import numpy as np
from afw_water_color import color_evidence
from afw_water_disparity_analysis import alignment


def rows():
    result=[('run',dict(event='header',finishedWaterColorDisparity=True))]
    for i in range(4):
        result.append(('run',dict(event='finished_frame_warp',frame=100+i,sourceEye=i%2,waterDetail=dict(model=1,
            mode='current_optically_visible_coherent_lookup',applied=True,opticalControlsFromCurrentMaterial=True,
            cutoffGameUnits=150,rangeGameUnits=160,power=2.8,
            source=dict(optics=[150,160,2.8],opticsReady=True,opticsReason='current_uniform_material_uploads')))))
    return result


class ColorEvidence(unittest.TestCase):
    def test_complete(self):self.assertTrue(color_evidence(rows())['complete'])
    def test_reject_stale_missing_or_mixed(self):
        for key,value in [('opticsReady',False),('opticsReason','multiple_material_optics'),('optics',[150,160]),('optics',[150,160,float('nan')])]:
            r=rows();r[1][1]['waterDetail']['source'][key]=value;self.assertFalse(color_evidence(r)['complete'])
        for key,value in [('power',1),('model',0),('applied',False),('opticalControlsFromCurrentMaterial',False)]:
            r=rows();r[1][1]['waterDetail'][key]=value;self.assertFalse(color_evidence(r)['complete'])
        self.assertFalse(color_evidence(rows()[:-1])['complete'])


class StereoPlacement(unittest.TestCase):
    def test_known_shift_and_identical_patch_support(self):
        rng=np.random.default_rng(420);a=rng.integers(0,256,(192,192,4),dtype='u1');a[:,:,3]=255
        water=np.ones((192,192),bool);path=np.full((192,192),20.)
        exact=alignment(a,a,water,path);shifted=alignment(a,np.roll(a,3,axis=1),water,path)
        # The three-point subpixel fit is slightly asymmetric even for an exact
        # integer match; check its subpixel precision, not machine zero.
        self.assertEqual(exact['patches'],shifted['patches']);self.assertAlmostEqual(exact['medianAbsoluteResidualPx'],0,delta=.01)
        self.assertAlmostEqual(shifted['medianAbsoluteResidualPx'],3,delta=.03)
        blank=alignment(a,np.zeros_like(a),water,path)
        self.assertEqual(exact['patches'],blank['patches']);self.assertEqual(blank['searchLimitedPatches'],blank['patches'])


if __name__=='__main__':unittest.main()
