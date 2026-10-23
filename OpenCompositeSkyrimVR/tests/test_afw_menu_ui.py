import copy
import unittest
from afw_menu_ui import accept_menu


class MenuAcceptance(unittest.TestCase):
    def setUp(self):
        self.expected={('run',f):dict(producers=1,readers=1,unknownWriters=0,posts={'ui_composite':1}) for f in (1,2)}
        eyes=[dict(eye=e,comparison=dict(available=True,changedBytes=0,
                  nativeContent=dict(visible=True,litPixels=100))) for e in (0,1)]
        self.events=[]
        for frame in (1,2):
            rows=[dict(event='owned_ui_end',phase=4,producerDraws=1,depthDraws=1,consumerReads=1,
                       readbackBudgetAvailable=True,results=eyes,nativeColorSeeds=0,
                       owner=dict(draws=1,failure='',nativeColorSeeds=0)),
                  dict(event='native_coordinate_depth_end',readbackBudgetAvailable=True,results=eyes,
                       report=dict(ready=True,failure='',nativeDepthImports=0)),
                  dict(event='owned_depth_consumers_end',readbackBudgetAvailable=True,results=eyes),
                  dict(event='depth_stream_end',report=dict(ownedMainDepth=True,mainValid=True,ownedDepthFailed=False,
                       failures={},auxiliaryColorCount=4,fullscreenDraws=1,
                       postEvents=[dict(pass_='ui_composite',success=True)],nativeSeedAudit=dict(images=[]))),
                  dict(event='frame_end',phase=4,colorPhase=4,colorFrame=True)]
            rows[3]['report']['postEvents'][0]['pass']=rows[3]['report']['postEvents'][0].pop('pass_')
            self.events.extend(('run',dict(frame=frame,**copy.deepcopy(r))) for r in rows)
    def row(self,event,frame=1):return next(r for _,r in self.events if r['event']==event and r['frame']==frame)
    def result(self,capture=True,world=True):return accept_menu(self.expected,self.events,capture,world)['complete']
    def test_accept(self):self.assertTrue(self.result())
    def test_empty_ui_rejected(self):
        self.row('owned_ui_end')['results'][0]['comparison']['nativeContent']=dict(visible=False,litPixels=0)
        self.assertFalse(self.result())
    def test_missing_eye(self):self.row('owned_ui_end')['results'].pop();self.assertFalse(self.result())
    def test_pixel_difference(self):self.row('owned_ui_end')['results'][1]['comparison']['changedBytes']=1;self.assertFalse(self.result())
    def test_missing_readback(self):self.row('owned_ui_end')['readbackBudgetAvailable']=False;self.assertFalse(self.result())
    def test_missing_frame(self):self.events=[(run,r) for run,r in self.events if r['frame']!=2];self.assertFalse(self.result())
    def test_duplicate(self):self.events.append(('run',copy.deepcopy(self.row('owned_ui_end'))));self.assertFalse(self.result())
    def test_wrong_phase(self):self.row('frame_end')['phase']=3;self.assertFalse(self.result())
    def test_unknown_ui_writer(self):self.expected['run',1]['unknownWriters']=1;self.assertFalse(self.result())
    def test_missing_post(self):self.row('depth_stream_end')['report']['postEvents']=[];self.assertFalse(self.result())
    def test_native_steady_state_input(self):
        self.row('depth_stream_end',2)['report']['nativeSeedAudit']['images']=[dict(bindings=[dict(input=dict(kind=0,target=3))])]
        self.assertFalse(self.result())
    def test_incomplete_capture(self):self.assertFalse(self.result(capture=False))
    def test_prior_world_failed(self):self.assertFalse(self.result(world=False))


if __name__=='__main__':unittest.main()
