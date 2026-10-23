import copy
import unittest
from afw_world_pipeline import REQUIRED, analyze


def pixel(eye,output=0):
    return dict(eye=eye,output=output,available=True,comparison=dict(available=True,changedBytes=0,
        motionVectorDifference=dict(compactNonfinitePixels=0,nativeNonfinitePixels=0)))


def fixture():
    rows=[]
    for frame in (1,2):
        for event,names in REQUIRED.items():
            stages=[]
            for name in sorted(names):
                stages.append(dict(stage=name,captured=True,programs={'hash':1},
                    results=[pixel(e,o) for e in (0,1) for o in (range(2) if name=='water_blend' else range(1))]))
            rows.append(('run',dict(event=event,frame=frame,report=dict(failure=''),results=stages)))
        rows.append(('run',dict(event='native_lighting_audit_end',frame=frame,report=dict(failure=''),results=[dict(stage='deferred_composite',captured=True,
            results=[pixel(e,o) for e in (0,1) for o in range(3)])])))
        rows.append(('run',dict(event='native_coordinate_depth_end',frame=frame,report=dict(materialNativeScreenInputBindings={},forwardNativeScreenInputBindings={}),results=[pixel(e) for e in (0,1)])))
        rows.append(('run',dict(event='native_forward_materials_end',frame=frame,matchedStartingColors=True,owner=dict(failure='',nativeColorSeeds=0),matchedHDRResults=[pixel(e) for e in (0,1)])))
        rows.append(('run',dict(event='depth_stream_end',frame=frame,report=dict(failures={},ownedDepthFailed=False,mainValid=True,ownedMainDepth=True))))
        rows.append(('run',dict(event='frame_end',frame=frame,phase=3,colorPhase=3,colorFrame=True)))
    return rows


class WorldPipelineTests(unittest.TestCase):
    def setUp(self):self.rows=fixture()
    def result(self):return analyze(self.rows,True)['complete']
    def test_complete(self):self.assertTrue(self.result())
    def test_capture_incomplete(self):self.assertFalse(analyze(self.rows,False)['complete'])
    def test_missing_stage(self):self.rows[0][1]['results'].pop();self.assertFalse(self.result())
    def test_changed_pixel(self):self.rows[0][1]['results'][0]['results'][0]['comparison']['changedBytes']=1;self.assertFalse(self.result())
    def test_duplicate_event(self):self.rows.append(copy.deepcopy(self.rows[0]));self.assertFalse(self.result())
    def test_wrong_phase(self):self.rows[-1][1]['phase']=4;self.assertFalse(self.result())
    def test_depth_missing(self):self.rows=[x for x in self.rows if x[1]['event']!='native_coordinate_depth_end'];self.assertFalse(self.result())
    def test_duplicate_eye(self):self.rows[0][1]['results'][0]['results'][1]['eye']=0;self.assertFalse(self.result())
    def test_nonfinite_motion(self):
        row=next(r for _,r in self.rows if r['event']=='native_lighting_audit_end')
        row['results'][0]['results'][2]['comparison']['motionVectorDifference']['compactNonfinitePixels']=1
        self.assertFalse(self.result())
    def test_native_forward_input(self):
        row=next(r for _,r in self.rows if r['event']=='native_coordinate_depth_end')
        row['report']['forwardNativeScreenInputBindings']={'unexpected':1};self.assertFalse(self.result())
    def test_missing_forward_result(self):
        row=next(r for _,r in self.rows if r['event']=='native_forward_materials_end')
        row['matchedHDRResults'].pop();self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
