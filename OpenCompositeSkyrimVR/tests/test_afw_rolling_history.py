import unittest
from afw_rolling_history import analyze
from afw_history_sequence import HISTORY_EVENTS
from test_afw_selected_eye import selected


def fixture():
    variants=[selected(0),selected(1)]
    header=variants[0][0][1].copy()
    header.update(alternateRealEyes=True,historyEyePolicy='previous_real_eye',nativeMaterialPrograms=13)
    rows=[('run',header)]
    for index in range(4):
        frame=index+1;eye=index%2
        current=[(run,row) for run,row in variants[eye] if row.get('frame')==frame]
        for _,row in current:
            if row['event'] in HISTORY_EVENTS:
                row['history'].update(activeEyeMask=1<<eye,historyPolicy='previous_real_eye',sourceEye=1-eye if index else None)
            if row['event']=='depth_stream_end':
                counts=[0,0];counts[eye]=3
                row['report'].update(ownedDepthFailed=False,ownedDepthCopies=2,sampledDepthImageCounts=counts)
                counts=[0,0];counts[eye]=1
                row['report']['waterInputs']=dict(activeEyeMask=1<<eye,failed=False,copies=1,materialDraws=78,readyMaterialDraws=78,snapshotImagesPerEye=counts)
            if row['event']=='frame_end':
                row.update(activeEyeMask=1<<eye,previousRealEye=1-eye if index else None,
                    previousEyeConstants=dict(fields=4 if index else 0,failure='',gpuReadback=False))
                state=dict(tracked=True,entriesKnown=True,uncertain=False,failed=False,entryPreparations=1,
                    stateSwaps=0,protectionChanges=0,commandLists=1)
                row['queryState']=state.copy()
                rows.append(('run',dict(event='query_checkpoint',boundary='frame_begin',frame=frame,phase=3,state=state.copy())))
        rows+=current
    return rows


class RollingHistoryTests(unittest.TestCase):
    def test_complete(self):self.assertTrue(analyze(fixture(),True)['complete'])

    def test_same_eye_history_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='alpha_history_commit' and row['frame']==2)['history']['sourceEye']=1
        self.assertFalse(analyze(rows,True)['complete'])

    def test_two_frame_old_history_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='water_history_commit' and row['frame']==3)['history']['previousFrame']=1
        self.assertFalse(analyze(rows,True)['complete'])

    def test_rebootstrap_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='volumetric_history_commit' and row['frame']==2)['history']['bootstrap']=True
        self.assertFalse(analyze(rows,True)['complete'])

    def test_missing_transform_retarget_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='frame_end' and row['frame']==2)['previousEyeConstants']['fields']=0
        self.assertFalse(analyze(rows,True)['complete'])

    def test_inactive_depth_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='depth_stream_end' and row['frame']==2)['report']['sampledDepthImageCounts'][0]=1
        self.assertFalse(analyze(rows,True)['complete'])

    def test_wrong_eye_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='frame_end' and row['frame']==3)['activeEyeMask']=2
        self.assertFalse(analyze(rows,True)['complete'])

    def test_native_reseed_rejected(self):
        rows=fixture()
        next(row for _,row in rows if row['event']=='depth_stream_end' and row['frame']==2)['report']['nativeColorInputSeeds']=1
        self.assertFalse(analyze(rows,True)['complete'])

    def test_missing_header_policy_rejected(self):
        rows=fixture();rows[0][1].pop('alternateRealEyes')
        self.assertFalse(analyze(rows,True)['complete'])

    def test_incomplete_rejected(self):self.assertFalse(analyze(fixture(),False)['complete'])


if __name__=='__main__':unittest.main()
