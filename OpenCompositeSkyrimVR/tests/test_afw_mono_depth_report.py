import unittest
import numpy as np
from afw_mono_depth_report import score

class DepthScoreTests(unittest.TestCase):
    def test_disjoint_error_partition_and_mask(self):
        truth=np.array([[.9,.9,.9,.9,.9,1,1,.9]],dtype='f4')
        candidate=np.array([[.9,np.nan,.8,.99,.90001,.9,1,0]],dtype='f4')
        world=np.array([[1,1,1,1,1,1,1,0]],dtype=bool)
        r=score(truth,candidate,world,1.00004)
        self.assertEqual(r['worldPixels'],7)
        self.assertEqual(r['unknown']['pixels'],1)
        self.assertEqual(r['tooNear']['pixels'],2)
        self.assertEqual(r['tooFar']['pixels'],1)
        self.assertEqual(r['withinTolerance']['pixels'],3)
        self.assertEqual(r['falseGeometryOnSky']['pixels'],1)
        self.assertEqual(r['geometryMissing']['pixels'],1)
    def test_invalid_depth_is_unknown(self):
        t=np.full((1,4),.8,dtype='f4')
        r=score(t,np.array([[np.inf,-1,1.1,np.nan]],dtype='f4'),np.ones_like(t,dtype=bool),1.00004)
        self.assertEqual(r['unknown']['pixels'],4)
    def test_empty_world(self):
        t=np.ones((1,1),dtype='f4');r=score(t,t,np.zeros_like(t,dtype=bool),1.00004)
        self.assertIsNone(r['unknown']['percent'])
    def test_depth_tolerance_gets_tighter_with_distance(self):
        t=np.array([[.9,.99]],dtype='f4');r=score(t,t-.0005,np.ones_like(t,dtype=bool),1.00004)
        self.assertEqual(r['withinTolerance']['pixels'],1)
        self.assertEqual(r['tooNear']['pixels'],1)

if __name__=='__main__':unittest.main()
