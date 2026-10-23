import copy
import unittest
from afw_selected_eye import analyze
from afw_world_pipeline import REQUIRED
from test_afw_history_sequence import sequence


def selected(eye):
    mask=1<<eye;rows=sequence()
    def filter_pixels(value):
        if isinstance(value,dict):
            for key,entry in list(value.items()):
                if isinstance(entry,list) and entry and all(isinstance(x,dict) and 'eye' in x for x in entry):
                    value[key]=[x for x in entry if x['eye']==eye]
                else:filter_pixels(entry)
        elif isinstance(value,list):
            for entry in value:filter_pixels(entry)
    for _,r in rows:
        filter_pixels(r)
        if r['event'] in ('depth_stream_end','native_coordinate_depth_end','native_screen_shadows_end'):
            r['report']['activeEyeMask']=mask
        if r['event']=='native_screen_shadows_end':r['report']['dispatches']=[6 if e==eye else 0 for e in (0,1)]
        if r['event'] in REQUIRED:
            r['producer']=dict(enabled=True,report=dict(activeEyeMask=mask),stages=[dict(draws=1,cameraDraws=1,dispatches=0,cameraDispatches=0)])
    rows.insert(0,('run',dict(event='header',activeEyeMask=mask)))
    return rows


class SelectedEyeTests(unittest.TestCase):
    def test_both_fixed_eyes(self):
        for eye in (0,1):self.assertTrue(analyze(selected(eye),True,1<<eye)['complete'])
    def test_two_eye_regression(self):
        from afw_history_sequence import analyze as history
        self.assertTrue(history(sequence(),True)['complete'])
    def test_inactive_shadow_dispatch_rejected(self):
        rows=selected(0)
        next(r for _,r in rows if r['event']=='native_screen_shadows_end')['report']['dispatches'][1]=1
        self.assertFalse(analyze(rows,True)['complete'])
    def test_inactive_result_rejected(self):
        rows=selected(0);r=next(r for _,r in rows if r['event']=='native_hdr_batch_end')
        extra=copy.deepcopy(r['results'][0]['results'][0]);extra['eye']=1;r['results'][0]['results'].append(extra)
        self.assertFalse(analyze(rows,True)['complete'])
    def test_wrong_producer_mask_rejected(self):
        rows=selected(0);next(r for _,r in rows if r['event']=='native_hdr_batch_end')['producer']['report']['activeEyeMask']=3
        self.assertFalse(analyze(rows,True)['complete'])
    def test_double_camera_draw_rejected(self):
        rows=selected(0);next(r for _,r in rows if r['event']=='native_hdr_batch_end')['producer']['stages'][0]['cameraDraws']=2
        self.assertFalse(analyze(rows,True)['complete'])
    def test_header_required(self):
        self.assertFalse(analyze(selected(0)[1:],True)['complete'])
    def test_history_rebootstrap_rejected(self):
        rows=selected(0);next(r for _,r in rows if r['event']=='alpha_history_commit' and r['frame']==2)['history']['bootstrap']=True
        self.assertFalse(analyze(rows,True)['complete'])
    def test_incomplete_execution_rejected(self):self.assertFalse(analyze(selected(0),False)['complete'])


if __name__=='__main__':unittest.main()
