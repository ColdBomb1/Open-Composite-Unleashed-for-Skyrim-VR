import copy
import unittest
import afw_ui_raster_origin as subject


class NativeUIRasterEvidence(unittest.TestCase):
    def setUp(self):
        self.rows=[('run',dict(event='finished_frame_ui',width=3647,rasterWidth=7294,
            nativeRasterCoordinates=True,shadedEyesPerReplay=1)) for _ in range(4)]

    def valid(self):return subject.raster_evidence(self.rows)['complete']
    def test_selected_native_raster(self):self.assertTrue(self.valid())
    def test_incomplete(self):
        self.rows.pop();self.assertFalse(self.valid())
    def test_translated_viewport(self):
        self.rows[0][1]['nativeRasterCoordinates']=False;self.assertFalse(self.valid())
    def test_compact_raster(self):
        self.rows[0][1]['rasterWidth']=3647;self.assertFalse(self.valid())
    def test_two_eye_shading(self):
        self.rows[0][1]['shadedEyesPerReplay']=2;self.assertFalse(self.valid())
    def test_missing_contract(self):
        del self.rows[0][1]['nativeRasterCoordinates'];self.assertFalse(self.valid())


if __name__=='__main__':unittest.main()
