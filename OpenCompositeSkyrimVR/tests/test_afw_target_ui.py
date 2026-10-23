import copy
import hashlib
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import afw_target_ui as subject


class TargetUIEvidence(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.base=Path(self.temp.name)
        self.rows=[('run',dict(event='header',finishedTargetUI=True))]
        for i in range(4):
            common=dict(frame=100+i,generation=10+i,width=8,height=8)
            event=dict(common,event='finished_frame_ui',ready=True,currentTargetUI=True,
                sourceEye=i%2,targetEye=1-i%2,nativeTargetInputs=0,worldPostProcessingAfterWarp=False,
                displayed=False,performanceMeasured=False,filesPending=i>=2,draws=2,
                referenceRealEyeUIDraws=2,retainedInputBytes=4096)
            self.rows += [('run',event),('run',dict(common,event='finished_frame_output',eye=i%2))]
            if i<2:continue
            ui=bytes([10,20,30,128])*64
            world=bytes([20,40,60,255])*64
            final=bytes([20,40,60,255])*64
            planes=[]
            for name,data in [('source-control',ui),('target-ui',ui),('final',final)]:
                planes.append(self.file('ui-frames',name,data,common))
            self.rows.append(('run',dict(event,event='finished_frame_ui_files',afterCaptureFrame=103,planes=planes)))
            self.rows.append(('run',dict(common,event='finished_frame_files',planes=[self.file('finished-frames','ui',ui,common)])))
            self.rows.append(('run',dict(common,event='finished_frame_player_files',planes=[self.file('player-frames','combined',world,common)])))

    def file(self,folder,name,data,common):
        root=self.base/'runtime/run'/folder;root.mkdir(parents=True,exist_ok=True)
        path=root/f'{common["frame"]}-{name}.bin';path.write_bytes(data)
        return dict(plane=name,file=path.name,width=8,height=8,format=28,sha256=hashlib.sha256(data).hexdigest())

    def event(self,name):return next(r for _,r in self.rows if r['event']==name)

    def result(self):
        with patch.object(subject,'BASE',self.base):return subject.ui_evidence(self.rows)['complete']

    def mutate(self,name,data):
        row=self.event('finished_frame_ui_files');p=next(p for p in row['planes'] if p['plane']==name)
        path=self.base/'runtime/run/ui-frames'/p['file'];path.write_bytes(data);p['sha256']=hashlib.sha256(data).hexdigest()

    def test_valid(self):self.assertTrue(self.result())
    def test_wrong_target_eye(self):
        self.event('finished_frame_ui')['targetEye']=0;self.assertFalse(self.result())
    def test_generation_mismatch(self):
        self.event('finished_frame_ui_files')['generation']+=1;self.assertFalse(self.result())
    def test_native_target_read(self):
        self.event('finished_frame_ui')['nativeTargetInputs']=1;self.assertFalse(self.result())
    def test_postprocessing_reintroduced(self):
        self.event('finished_frame_ui')['worldPostProcessingAfterWarp']=True;self.assertFalse(self.result())
    def test_source_control_mismatch(self):
        self.mutate('source-control',bytes([11,20,30,128])*64);self.assertFalse(self.result())
    def test_bad_composite(self):
        self.mutate('final',bytes([50,40,60,255])*64);self.assertFalse(self.result())
    def test_ui_disappeared(self):
        self.mutate('target-ui',bytes([0,0,0,255])*64);self.assertFalse(self.result())
    def test_missing_files(self):
        self.rows=[(run,r) for run,r in self.rows if r['event']!='finished_frame_ui_files'];self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
