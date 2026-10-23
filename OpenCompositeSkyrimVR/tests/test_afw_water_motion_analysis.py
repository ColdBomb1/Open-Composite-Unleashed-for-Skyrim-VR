import unittest
import numpy as np
from afw_water_motion_analysis import motion_statistics, layer_depth_statistics


class MotionAnalysis(unittest.TestCase):
    def setUp(self):
        self.camera=dict(vp=np.eye(4).flatten().tolist(),previousVP=np.eye(4).flatten().tolist(),origin=[0,0,0],previousOrigin=[0,0,0])
        self.mask=np.ones((16,32),dtype=bool);self.depth=np.full((16,32),0x800000,dtype='u4')
        self.motion=np.zeros((16,32,2),dtype='f2')
    def result(self):return motion_statistics(self.camera,self.mask,self.depth,self.motion)
    def test_static(self):self.assertEqual(self.result()['approximateStaticAcceptedPixels'],512)
    def test_known_projection_offset(self):
        self.camera['previousVP'][12]=.2;self.motion[:,:,0]=.1
        self.assertEqual(self.result()['approximateStaticAcceptedPixels'],512)
    def test_wrong_eye_motion(self):
        self.motion[:,:,0]=2
        self.assertEqual(self.result()['errorOver32Pixels'],512)
    def test_empty_water(self):self.mask[:]=False;self.assertFalse(self.result()['available'])
    def test_clear_depth_excluded(self):self.depth[:]=0xffffff;self.assertFalse(self.result()['available'])


class LayerDepthAnalysis(unittest.TestCase):
    def setUp(self):
        self.surface=np.full((3,4),0x800000,dtype='u4')
        self.opaque=np.full((3,4),0xc00000,dtype='u4');self.mask=np.ones((3,4),dtype=bool)
    def result(self):return layer_depth_statistics(self.surface,self.opaque,self.mask,1.,100.,.1,100.)
    def test_underwater_depth(self):
        r=self.result();self.assertEqual(r['opaqueBehindSurfacePixels'],12)
        self.assertAlmostEqual(r['signedDisparityDifferenceMedian'],2.475,places=5)
        self.assertEqual(r['disparityDifferenceOverOnePixel'],12)
    def test_same_depth(self):
        self.opaque[:]=self.surface;r=self.result()
        self.assertEqual(r['opaqueBehindSurfacePixels'],0)
        self.assertEqual(r['absoluteDisparityDifferencePercentiles'],[0.]*7)
    def test_stencil_does_not_change_depth(self):
        expected=self.result();self.surface|=0xff000000;self.assertEqual(self.result(),expected)
    def test_occluding_land(self):
        self.opaque[:]=0;r=self.result();self.assertEqual(r['opaqueInFrontPixels'],12)
        self.assertLess(r['signedDisparityDifferenceMedian'],0)
    def test_no_coverage(self):self.mask[:]=False;self.assertFalse(self.result()['available'])
    def test_clear_opaque(self):self.opaque[:]=0xffffff;self.assertFalse(self.result()['available'])
    def test_invalid_camera(self):
        with self.assertRaises(ValueError):layer_depth_statistics(self.surface,self.opaque,self.mask,10,1,1,1)
    def test_extent_mismatch(self):
        with self.assertRaises(ValueError):layer_depth_statistics(self.surface,self.opaque,self.mask[:2],1,100,1,1)


if __name__=='__main__':unittest.main()
