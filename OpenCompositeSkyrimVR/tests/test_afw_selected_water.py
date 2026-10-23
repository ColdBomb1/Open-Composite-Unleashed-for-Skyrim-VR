import unittest
from afw_selected_water import water_input_ownership


def reports(eye):
    counts=[0,0];counts[eye]=1
    rows=[('run',dict(event='depth_stream_end',frame=i,report=dict(waterInputs=dict(activeEyeMask=1<<eye,
        failed=False,copies=1,materialDraws=78,readyMaterialDraws=78,snapshotImagesPerEye=counts.copy())))) for i in range(4)]
    return rows+[('run',dict(event='frame_end',frame=i,phase=3,colorFrame=True)) for i in range(4)]


class WaterOwnershipTests(unittest.TestCase):
    def test_selected_eyes(self):
        for eye in (0,1):self.assertTrue(water_input_ownership(reports(eye),1<<eye)['waterInputOwnership'])

    def test_inactive_snapshot_rejected(self):
        rows=reports(0);rows[0][1]['report']['waterInputs']['snapshotImagesPerEye'][1]=1
        self.assertFalse(water_input_ownership(rows,1)['waterInputOwnership'])

    def test_missing_active_snapshot_rejected(self):
        rows=reports(1);rows[0][1]['report']['waterInputs']['snapshotImagesPerEye'][1]=0
        self.assertFalse(water_input_ownership(rows,2)['waterInputOwnership'])

    def test_unready_material_rejected(self):
        rows=reports(0);rows[0][1]['report']['waterInputs']['readyMaterialDraws']=77
        self.assertFalse(water_input_ownership(rows,1)['waterInputOwnership'])

    def test_failed_source_rejected(self):
        rows=reports(0);rows[0][1]['report']['waterInputs']['failed']=True
        self.assertFalse(water_input_ownership(rows,1)['waterInputOwnership'])

    def test_incomplete_frame_rejected(self):
        self.assertFalse(water_input_ownership(reports(0)[:-1],1)['waterInputOwnership'])


if __name__=='__main__':unittest.main()
