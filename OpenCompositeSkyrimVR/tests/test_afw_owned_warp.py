import unittest
from afw_owned_warp import analyze
from test_afw_utility_depth import fixture as source_fixture


def fixture():
    rows=source_fixture();rows[0][1]['finishedWorldWarp']=True
    for i in range(4):
        rows.append(('run',dict(event='finished_frame_warp',frame=i+1,sourceEye=i%2,targetEye=1-i%2,
            ready=True,sourceLayout='private_single_eye',nativeTargetInputs=0,compositedColorInputs=0,uiInputs=0,
            postProcessingAfterWarp=False,displayed=False,historyUsed=i>0,camera=dict(ready=True,gpuReadback=False))))
    return rows


class OwnedWarpTests(unittest.TestCase):
    def test_complete(self):
        r=analyze(fixture(),True);self.assertTrue(r['complete']);self.assertTrue(r['privateWarpBoundary']);self.assertFalse(r['performanceMeasured'])
    def test_no_native_partner(self):
        rows=fixture();rows[-1][1]['nativeTargetInputs']=1;self.assertFalse(analyze(rows,True)['complete'])
    def test_no_composited_source(self):
        rows=fixture();rows[-1][1]['compositedColorInputs']=1;self.assertFalse(analyze(rows,True)['complete'])
    def test_no_post_warp_processing(self):
        rows=fixture();rows[-1][1]['postProcessingAfterWarp']=True;self.assertFalse(analyze(rows,True)['complete'])
    def test_camera_required(self):
        rows=fixture();rows[-1][1]['camera']['ready']=False;self.assertFalse(analyze(rows,True)['complete'])
    def test_frame_must_match(self):
        rows=fixture();rows[-1][1]['frame']=33;self.assertFalse(analyze(rows,True)['complete'])
    def test_history_must_continue(self):
        rows=fixture();rows[-1][1]['historyUsed']=False;self.assertFalse(analyze(rows,True)['complete'])
    def test_missing_warp(self):self.assertFalse(analyze(fixture()[:-1],True)['complete'])


if __name__=='__main__':unittest.main()
