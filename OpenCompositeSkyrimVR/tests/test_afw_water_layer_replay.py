import unittest
import numpy as np
from afw_water_layer_replay import hybrid_depth


class DepthControls(unittest.TestCase):
    def test_endpoints_and_stencil(self):
        a=np.array([[0xa0000010,0xb0000020]],dtype='u4');b=np.array([[0x30,0x60]],dtype='u4');m=np.ones(a.shape,dtype=bool)
        np.testing.assert_array_equal(hybrid_depth(a,b,m,0),a)
        np.testing.assert_array_equal(hybrid_depth(a,b,m,1),[[0xa0000030,0xb0000060]])
        np.testing.assert_array_equal(hybrid_depth(a,b,m,.5),[[0xa0000020,0xb0000040]])
        np.testing.assert_array_equal(a,[[0xa0000010,0xb0000020]])
    def test_exclusions(self):
        a=np.array([[10,10,0xffffff,10]],dtype='u4');b=np.array([[20,9,30,0xffffff]],dtype='u4');m=np.array([[False,True,True,True]])
        np.testing.assert_array_equal(hybrid_depth(a,b,m,1),a)
    def test_invalid_weight(self):
        with self.assertRaises(ValueError):hybrid_depth(np.ones((1,1)),np.ones((1,1)),np.ones((1,1)),2)


if __name__=='__main__':unittest.main()
