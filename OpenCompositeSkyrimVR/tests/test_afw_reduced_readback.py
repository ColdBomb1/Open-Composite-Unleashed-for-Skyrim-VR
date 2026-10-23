import unittest
from afw_reduced_readback import analyze, merge_deferred_files
from afw_world_pipeline import REQUIRED
from test_afw_finished_output import fixture as output_fixture


def fixture():
    rows=output_fixture();rows[0][1]['captureImageComparisons']=False
    for _,row in rows:
        if row['event']=='frame_end':
            row.update(captureImageComparisons=False,readbackBytes=0,diagnosticFrameWallMs=50)
        if row['event'] in REQUIRED:
            row['producer']['report'].update(failure='',imageComparisons=False)
            row['producer']['stages']=[dict(stage=name,draws=1,cameraDraws=1,dispatches=0,cameraDispatches=0) for name in REQUIRED[row['event']]]
    for index in range(4):
        rows.append(('run',dict(event='connected_compute',frame=index+1,phase=3,motionCoverageRequired=True,
            motionCoverageComplete=True,imageComparisons=False,
            motionValidity=[dict(eye=index%2,available=True,nonfinitePixels=0)])))
    return rows


class ReducedReadbackTests(unittest.TestCase):
    def test_complete(self):
        result=analyze(fixture(),True)
        self.assertTrue(result['complete']);self.assertFalse(result['pixelEquivalenceMeasured'])
    def test_bad_motion(self):
        rows=fixture();next(r for _,r in rows if r['event']=='connected_compute')['motionValidity'][0]['nonfinitePixels']=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_missing_motion(self):
        rows=[(o,r) for o,r in fixture() if r['event']!='connected_compute']
        self.assertFalse(analyze(rows,True)['complete'])
    def test_missing_stage(self):
        rows=fixture();next(r for _,r in rows if r['event']=='native_terminal_batch_end')['producer']['stages'].pop()
        self.assertFalse(analyze(rows,True)['complete'])
    def test_full_readbacks_enabled(self):
        rows=fixture();rows[0][1]['captureImageComparisons']=True
        self.assertFalse(analyze(rows,True)['complete'])
    def test_recurring_native_history(self):
        rows=fixture();next(r for _,r in rows if r['event']=='depth_stream_end' and r['frame']==2)['report']['nativeColorInputSeeds']=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_counted_image_readback(self):
        rows=fixture();next(r for _,r in rows if r['event']=='frame_end')['readbackBytes']=10
        self.assertFalse(analyze(rows,True)['complete'])
    def test_unknown_wall_duration(self):
        rows=fixture();next(r for _,r in rows if r['event']=='frame_end').pop('diagnosticFrameWallMs')
        self.assertFalse(analyze(rows,True)['complete'])
    def test_incomplete(self):self.assertFalse(analyze(fixture(),False)['complete'])
    def deferred(self):
        rows=fixture();saves=[]
        for run,r in rows:
            if r['event']!='finished_frame_output':continue
            r['filesPending']=r['frame']>=3
            if r['filesPending']:saves.append((run,dict(event='finished_frame_files',frame=r['frame'],eye=r['eye'],generation=r['generation'],afterCaptureFrame=4,planes=r['planes'])))
            r['planes']=[]
        return rows+saves
    def test_deferred_files(self):
        rows=self.deferred();self.assertTrue(merge_deferred_files(rows));self.assertTrue(analyze(rows,True)['complete'])
    def test_wrong_save_frame(self):
        rows=self.deferred();rows[-1][1]['afterCaptureFrame']=3
        self.assertFalse(merge_deferred_files(rows))
    def test_duplicate_save(self):
        rows=self.deferred();rows[-1]=rows[-2]
        self.assertFalse(merge_deferred_files(rows))


if __name__=='__main__':unittest.main()
