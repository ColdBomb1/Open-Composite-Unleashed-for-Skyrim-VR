import unittest
from afw_utility_depth import analyze
from test_afw_reduced_readback import fixture as previous_fixture


def fixture():
    rows=previous_fixture()
    rows[0][1].update(nativeMaterialPrograms=24,captureReferenceControls=False)
    for _,row in rows:
        if row['event']=='frame_end':row['diagnosticWorkWallMs']=dict(begin=1,commands=30,operations=15,end=1)
        if row['event']=='depth_stream_end':
            for name in ('nativeHDRSampling','nativeTerminalSampling','nativeVolumetricSampling'):
                row['report'][name]=dict(control=dict(referenceEnabled=False,allocatedBytes=0,failure=''))
    return rows


class UtilityCaptureTests(unittest.TestCase):
    def test_complete(self):
        r=analyze(fixture(),True)
        self.assertTrue(r['complete']);self.assertTrue(r['referenceControlsOmitted'])
        self.assertFalse(r['pixelEquivalenceMeasured']);self.assertFalse(r['performanceMeasured'])
    def test_old_library(self):
        rows=fixture();rows[0][1]['nativeMaterialPrograms']=13
        self.assertFalse(analyze(rows,True)['complete'])
    def test_reference_policy(self):
        rows=fixture();rows[0][1]['captureReferenceControls']=True
        self.assertFalse(analyze(rows,True)['complete'])
    def test_reference_allocations(self):
        rows=fixture();next(r for _,r in rows if r['event']=='depth_stream_end')['report']['nativeHDRSampling']['control']['allocatedBytes']=40
        self.assertFalse(analyze(rows,True)['complete'])
    def test_missing_phase_timing(self):
        rows=fixture();next(r for _,r in rows if r['event']=='frame_end')['diagnosticWorkWallMs'].pop('operations')
        self.assertFalse(analyze(rows,True)['complete'])
    def test_retained_history_guard(self):
        rows=fixture();next(r for _,r in rows if r['event']=='depth_stream_end' and r['frame']==2)['report']['nativeColorInputSeeds']=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_retained_finite_guard(self):
        rows=fixture();next(r for _,r in rows if r['event']=='connected_compute')['motionValidity'][0]['nonfinitePixels']=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_unrelated_menu_frames(self):
        rows=fixture()+[('run',dict(event='depth_stream_end',frame=99,phase=4,report={}))]
        self.assertTrue(analyze(rows,True)['complete'])
    def test_missing_world_control(self):
        rows=fixture();next(r for _,r in rows if r['event']=='depth_stream_end')['report'].pop('nativeHDRSampling')
        self.assertFalse(analyze(rows,True)['complete'])


if __name__=='__main__':unittest.main()
