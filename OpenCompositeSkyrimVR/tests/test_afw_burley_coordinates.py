import unittest
from pathlib import Path
from afw_burley_coordinates import patch,patch_entry,OLD


class BurleyCoordinatesTests(unittest.TestCase):
    def setUp(self):
        self.source=(Path(__file__).parent/'artifacts/v251-deferred-coordinates/lighting-overlay/SubsurfaceScattering/Burley.hlsli').read_text()
    def test_original_branch_retained(self):
        result=patch(self.source)
        self.assertIn('#else\n'+OLD+'\n#endif',result)
        self.assertNotIn('diffusionDim.x *= 2.0',result)
        self.assertNotIn('diffusionDim.z *= 0.5',result)
    def test_local_storage(self):
        result=patch(self.source)
        self.assertIn('samplePixcoord.x -= eyeIndex * (uint(SharedData::BufferDim.x) / 2u)',result)
        self.assertIn('mad(float2(diffusionPixel) + 0.5, diffusionDim.zw, uvOffset)',result)
    def test_reapply_rejected(self):
        with self.assertRaises(AssertionError):patch(patch(self.source))
    def test_unknown_source_rejected(self):
        with self.assertRaises(AssertionError):patch('unrelated')
    def test_compact_dispatch_guard(self):
        source='\tif (any(DTid.xy >= uint2(SharedData::BufferDim.xy)))'
        result=patch_entry(source)
        self.assertIn('SharedData::BufferDim.xy * float2(0.5, 1.0)',result)
        self.assertIn('#else\n'+source,result)


if __name__=='__main__':unittest.main()
