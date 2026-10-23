import copy
import unittest
from afw_history_sequence import analyze,HISTORY_EVENTS
from test_afw_world_pipeline import fixture


def sequence():
    rows=fixture()
    later=copy.deepcopy(rows)
    for _,r in later:r['frame']+=2
    rows+=later
    for frame in range(1,5):
        for event in HISTORY_EVENTS:
            rows.append(('run',dict(event=event,frame=frame,success=True,history=dict(bootstrap=frame==1,ready=frame>1,committed=True,previousFrame=frame-1 if frame>1 else None))))
        rows.append(('run',dict(event='native_screen_shadows_end',frame=frame,report=dict(failure='',diagnosticNativeMaterialControl=False,nativeMaterialControlReads=0,materialReads=5,originalComputeShader=True,dispatches=[6,6]))))
    for _,r in rows:
        if r.get('event')=='depth_stream_end':r['report'].update(nativeDepthSeeded=False,computeNativeSeedImages=0,nativeRetainedColorSeeds=0,nativeColorInputSeeds=5 if r['frame']==1 else 0,
            alphaHistoryImports=1,exposureHistoryImports=1,ownedHistoryImageImports=2,waterHistoryImports=1)
    return rows


class HistorySequenceTests(unittest.TestCase):
    def setUp(self):self.rows=sequence()
    def result(self):return analyze(self.rows,True)['complete']
    def event(self,name,frame=3):return next(r for _,r in self.rows if r['event']==name and r['frame']==frame)
    def test_complete(self):self.assertTrue(self.result())
    def test_missing_frame(self):self.rows=[x for x in self.rows if x[1]['frame']!=4];self.assertFalse(self.result())
    def test_gap(self):
        for _,r in self.rows:
            if r['frame']==4:r['frame']=5
        self.assertFalse(self.result())
    def test_duplicate(self):self.rows.append(('run',copy.deepcopy(self.event('frame_end'))));self.assertFalse(self.result())
    def test_rebootstrap(self):self.event('water_history_commit')['history']['bootstrap']=True;self.assertFalse(self.result())
    def test_wrong_history(self):self.event('alpha_history_commit')['history']['previousFrame']=1;self.assertFalse(self.result())
    def test_shadow_control(self):self.event('native_screen_shadows_end')['report']['nativeMaterialControlReads']=1;self.assertFalse(self.result())
    def test_native_import(self):self.event('depth_stream_end')['report']['nativeColorInputSeeds']=1;self.assertFalse(self.result())
    def test_stage_mismatch(self):self.event('native_hdr_batch_end')['results'][0]['results'][0]['comparison']['changedBytes']=1;self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
