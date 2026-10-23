from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import afw_finished_pair as subject


class FinishedPairEvidence(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup);self.base=Path(self.temp.name)
        self.rows=[]
        for i in range(4):
            frame=100+i;common=dict(frame=frame,generation=20+i,width=8,height=8)
            event=dict(common,event='finished_frame_pair',ready=True,readyEyeMask=3,sourceEye=i%2,targetEye=1-i%2,
                sourceBoundary='sealed_post_ui',targetBoundary='world_player_then_current_ui',reference='observed_renderer_grid_and_projection',
                nativeTargetInputs=0,postPublicationShaderCalls=0,xrAcquired=False,xrReleased=False,displayed=False,performanceMeasured=False,filesPending=i>=2)
            self.rows += [('run',event),('run',dict(common,event='finished_frame_output',eye=i%2)),('run',dict(common,event='finished_frame_ui',sourceEye=i%2))]
            if i<2:continue
            planes=[];source=[];target=[]
            for eye in (0,1):
                data=bytes([40+eye,50,60,255])*64
                plane=self.file('pair-frames',f'{frame}-eye{eye}',data);plane.update(eye=eye);planes.append(plane)
                name='composite' if eye==i%2 else 'final';folder='finished-frames' if eye==i%2 else 'ui-frames'
                p=self.file(folder,f'{frame}-{name}',data);p.update(plane=name)
                (source if eye==i%2 else target).append(p)
            self.rows += [('run',dict(event,event='finished_frame_pair_files',afterCaptureFrame=103,planes=planes)),
                ('run',dict(common,event='finished_frame_files',planes=source)),('run',dict(common,event='finished_frame_ui_files',planes=target))]

    def file(self,folder,name,data):
        path=self.base/'runtime/run'/folder/f'{name}.bin';path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(data)
        return dict(file=path.name,width=8,height=8,format=28,sha256=subject.sha(path))
    def event(self,name):return next(r for _,r in self.rows if r['event']==name)
    def valid(self):
        with patch.object(subject,'BASE',self.base):return subject.pair_evidence(self.rows)['complete']
    def test_complete_pair(self):self.assertTrue(self.valid())
    def test_wrong_eye(self):self.event('finished_frame_pair')['sourceEye']=1;self.assertFalse(self.valid())
    def test_wrong_generation(self):self.event('finished_frame_pair')['generation']+=1;self.assertFalse(self.valid())
    def test_unfinished_target(self):self.event('finished_frame_pair')['targetBoundary']='world_only';self.assertFalse(self.valid())
    def test_postprocess(self):self.event('finished_frame_pair')['postPublicationShaderCalls']=1;self.assertFalse(self.valid())
    def test_xr_claim(self):self.event('finished_frame_pair')['xrReleased']=True;self.assertFalse(self.valid())
    def test_incomplete(self):self.rows.pop(0);self.assertFalse(self.valid())
    def test_bad_pixels(self):
        p=self.event('finished_frame_pair_files')['planes'][0];path=self.base/'runtime/run/pair-frames'/p['file'];path.write_bytes(bytes(256));p['sha256']=subject.sha(path);self.assertFalse(self.valid())
    def test_misrouted_pixels(self):
        p=self.event('finished_frame_pair_files')['planes'];p[0]['file'],p[1]['file']=p[1]['file'],p[0]['file'];p[0]['sha256'],p[1]['sha256']=p[1]['sha256'],p[0]['sha256'];self.assertFalse(self.valid())


if __name__=='__main__':unittest.main()
