import unittest
from afw_selected_depth_copy import depth_copy_ownership


def reports(eye):
    counts=[0,0];counts[eye]=2
    return [('run',dict(event='depth_stream_end',frame=i,report=dict(activeEyeMask=1<<eye,
        ownedDepthFailed=False,ownedDepthCopies=1,sampledDepthImageCounts=counts.copy()))) for i in range(4)] + [
        ('run',dict(event='frame_end',frame=i,phase=3,colorFrame=True)) for i in range(4)]


class SelectedDepthCopyTests(unittest.TestCase):
    def test_each_selected_eye(self):
        for eye in (0,1):self.assertTrue(depth_copy_ownership(reports(eye),1<<eye)['depthCopyOwnership'])

    def test_inactive_image_rejected(self):
        rows=reports(0);rows[3][1]['report']['sampledDepthImageCounts'][1]=1
        self.assertFalse(depth_copy_ownership(rows,1)['depthCopyOwnership'])

    def test_missing_active_image_rejected(self):
        rows=reports(1);rows[3][1]['report']['sampledDepthImageCounts'][1]=0
        self.assertFalse(depth_copy_ownership(rows,2)['depthCopyOwnership'])

    def test_failed_owner_rejected(self):
        rows=reports(0);rows[3][1]['report']['ownedDepthFailed']=True
        self.assertFalse(depth_copy_ownership(rows,1)['depthCopyOwnership'])

    def test_missing_copy_rejected(self):
        rows=reports(0);rows[3][1]['report']['ownedDepthCopies']=0
        self.assertFalse(depth_copy_ownership(rows,1)['depthCopyOwnership'])

    def test_missing_frame_rejected(self):
        self.assertFalse(depth_copy_ownership(reports(0)[:-1],1)['depthCopyOwnership'])


if __name__=='__main__':unittest.main()
