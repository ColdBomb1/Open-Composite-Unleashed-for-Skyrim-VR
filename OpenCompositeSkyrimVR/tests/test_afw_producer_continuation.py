import copy
import unittest

from afw_producer_continuation import continuation_evidence


def fixture(anchor=100):
    rows=[dict(event='header',frames=8,nativeExtent=[22,11],nativeRenderingSuppressed=False,commandCapture=False,imageCapture=False)]
    execution=[]
    for index in range(8):
        frame=(anchor+index+1)&0xffffffff;eye=index%2
        base=dict(frame=frame,generation=10+index,width=11,height=11,sourceEye=eye,targetEye=1-eye,
            ready=True,filesPending=False,nativeTargetInputs=0)
        rows += [dict(event='frame_end',frame=frame,producerContinuation=True,colorFrame=True,
            completionBoundary='final_ui_return',activeEyeMask=1<<eye,frameReadbackBytes=0,sampleReadbackBytes=0,forwardAuditReadbackBytes=0,
            queryState=dict(tracked=True,entriesKnown=True,activeQueries=0,failed=False,uncertain=False)),
            dict(event='finished_frame_output',frame=frame,generation=10+index,eye=eye,width=11,height=11,
                failure='',ready=True,filesPending=False),
            dict(event='finished_frame_warp',**base,historyUsed=True,postProcessingAfterWarp=False),
            dict(event='finished_frame_player',**base,historyUsed=True,postProcessingAfterWarp=False),
            dict(event='finished_frame_ui',**base),dict(event='finished_frame_pair',**base,fov=[[-1.,1.,1.,-1.]]*2),
            dict(event='finished_pair_readiness',frame=frame,historyRequired=True,worldHistory=True,playerHistory=True,displayReady=True),
            dict(event='finished_pair_route',frame=frame,control=frame,ready=True,wholePairPinned=True,colorSpace=0,flags=0,width=11,height=11,
                expectedFov=[[-1.,1.,1.,-1.]]*2,runtimeFov=[[-1.,1.,1.,-1.]]*2),
            dict(event='finished_pair_submit_closed',frame=frame,control=frame,complete=True),
            dict(event='finished_boundary_tail',frame=frame,complete=True,writes=0)]
        for physical in (0,1):
            rows.append(dict(event='finished_pair_submit_eye',frame=frame,control=frame,sourceEye=eye,eye=physical,nativeResult=0,
                submittedPrivatePair=True,runtimeProjectionMatched=True,argumentsUnchanged=False,observationCopies=False,
                observationTextureAllocations=0,observationCopyCommands=0))
        depth=dict(ownedDepthFailed=False,failures={},allocationFailure=None,
            producerStorage=dict(enabled=True,rejections=0),producerPrograms=dict(enabled=True,evictions=0))
        for name,leases in (('alphaHistory',1),('exposureHistory',1),('volumetricHistory',2),('waterHistory',1)):
            depth[name]=dict(frame=frame,previousFrame=(frame-1)&0xffffffff,ready=True,committed=True,storageLeases=leases,
                activeEyeMask=1<<eye,sourceEye=1-eye)
        rows.append(dict(event='depth_stream_end',frame=frame,report=depth))
        execution += [dict(event='producer_frame_begin',frame=frame,phase=3,commandCapture=False,cpuSnapshotPersistence=False),
            dict(event='producer_frame_end',frame=frame,phase=3,commands=7,resourceOperations=4,commandCapture=False,
                cpuSnapshotBytes=0,cpuSnapshotHashes=0,stateSnapshotHashes=0,stateSnapshots=0,commandSnapshots=0)]
    execution.append(dict(event='summary',reason='complete',failed=False,producerContinuationFrames=8,
        producerContinuationLimit=8,producerContinuationCommands=56,producerContinuationOperations=32))
    return rows,execution


class ContinuationEvidence(unittest.TestCase):
    def setUp(self):self.rows,self.execution=fixture()
    def complete(self):return continuation_evidence(self.rows,self.execution,100,[22,11])['complete']
    def event(self,name):return next(r for r in self.rows if r['event']==name)

    def test_full_pairs(self):self.assertTrue(self.complete())
    def test_frame_wrap(self):
        rows,execution=fixture(0xfffffffb)
        self.assertTrue(continuation_evidence(rows,execution,0xfffffffb,[22,11])['complete'])
    def test_capture_work_rejected(self):
        baseline=copy.deepcopy(self.execution)
        for field in ('cpuSnapshotBytes','cpuSnapshotHashes','stateSnapshotHashes','stateSnapshots','commandSnapshots'):
            self.execution=copy.deepcopy(baseline)
            self.execution[1][field]=1
            self.assertFalse(self.complete(),field)
    def test_command_record_rejected(self):
        self.execution.append(dict(event='command',frame=101));self.assertFalse(self.complete())
    def test_gap_or_incomplete_sequence(self):
        self.event('frame_end')['frame']=103;self.assertFalse(self.complete())
    def test_stale_history(self):
        self.event('depth_stream_end')['report']['alphaHistory']['previousFrame']=98;self.assertFalse(self.complete())
    def test_submission_failure(self):
        self.event('finished_pair_submit_eye')['nativeResult']=-1;self.assertFalse(self.complete())
    def test_projection_mismatch(self):
        self.event('finished_pair_route')['runtimeFov']=[[0.,0.,0.,0.]]*2;self.assertFalse(self.complete())
    def test_hidden_image_capture(self):
        self.rows.append(dict(event='finished_frame_files',frame=101));self.assertFalse(self.complete())
    def test_duplicate_missing_output(self):
        self.rows.append(copy.deepcopy(self.event('finished_frame_ui')));self.assertFalse(self.complete())
    def test_memory_or_completion_failure(self):
        self.event('depth_stream_end')['report']['producerStorage']['rejections']=1;self.assertFalse(self.complete())
    def test_tail_write(self):
        self.event('finished_boundary_tail')['writes']=1;self.assertFalse(self.complete())
    def test_query_uncertainty(self):
        self.event('frame_end')['queryState']['uncertain']=True;self.assertFalse(self.complete())
    def test_anchor_eye_is_preserved(self):
        self.assertFalse(continuation_evidence(self.rows,self.execution,100,[22,11],anchor_eye=0)['complete'])


if __name__=='__main__':unittest.main()
