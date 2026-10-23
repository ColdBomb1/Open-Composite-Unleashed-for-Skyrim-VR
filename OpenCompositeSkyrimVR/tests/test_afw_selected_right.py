import unittest

from afw_selected_right import analyze
from test_afw_selected_eye import selected


def fixture(eye=1):
    rows=selected(eye)
    for _,row in list(rows):
        if row['event']=='depth_stream_end':
            counts=[0,0];counts[eye]=2
            row['report'].update(ownedDepthFailed=False,ownedDepthCopies=1,sampledDepthImageCounts=counts)
            counts=[0,0];counts[eye]=1
            row['report']['waterInputs']=dict(activeEyeMask=1<<eye,failed=False,copies=1,
                materialDraws=78,readyMaterialDraws=78,snapshotImagesPerEye=counts)
        if row['event']=='frame_end':
            state=dict(tracked=True,entriesKnown=True,uncertain=False,failed=False,entryPreparations=1,
                stateSwaps=0,protectionChanges=0,commandLists=1)
            row['queryState']=state.copy()
            rows.append(('run',dict(event='query_checkpoint',boundary='frame_begin',frame=row['frame'],phase=3,state=state.copy())))
    return rows


class RightEyeCaptureTests(unittest.TestCase):
    def test_complete_right_eye(self):
        result=analyze(fixture(),True)
        self.assertTrue(result['complete'])
        self.assertEqual(result['activeEyeMask'],2)

    def test_left_eye_cannot_qualify_right(self):
        self.assertFalse(analyze(fixture(0),True)['complete'])

    def test_left_depth_allocation_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='depth_stream_end')['report']['sampledDepthImageCounts'][0]=1
        self.assertFalse(analyze(rows,True)['complete'])

    def test_left_water_allocation_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='depth_stream_end')['report']['waterInputs']['snapshotImagesPerEye'][0]=1
        self.assertFalse(analyze(rows,True)['complete'])

    def test_uncertain_queries_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='frame_end')['queryState']['uncertain']=True
        self.assertFalse(analyze(rows,True)['complete'])

    def test_incomplete_execution_rejected(self):
        self.assertFalse(analyze(fixture(),False)['complete'])


if __name__=='__main__':unittest.main()
