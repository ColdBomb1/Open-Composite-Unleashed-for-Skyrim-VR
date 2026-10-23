import hashlib
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import afw_player_reconstruction as subject


class PlayerEvidence(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(); self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.rows = [('run', dict(event='header', finishedPlayerReconstruction=True))]
        for index in range(4):
            common = dict(frame=100+index, generation=10+index, width=8, height=8)
            event = dict(common, event='finished_frame_player', ready=True, worldPlayerSeparated=True,
                         sourceEye=index%2, targetEye=1-index%2, historyUsed=index>0,
                         nativeTargetInputs=0, additionalMaterialDraws=0, uiInputs=0,
                         postProcessingAfterWarp=False, displayed=False, filesPending=index>=2, draws=2)
            self.rows += [('run', event), ('run', dict(common, event='finished_frame_output',eye=index%2)),
                          ('run', dict(common, event='finished_frame_warp',sourceEye=index%2,targetEye=1-index%2,playerMode='retained_player_separated'))]
            if index>=2:
                folder=self.base/'runtime/run/player-frames'; folder.mkdir(parents=True, exist_ok=True)
                planes=[]
                for name in ('source-mask','player','combined','depth'):
                    data = bytes([1])*64 if name=='source-mask' else struct.pack('<64f', *([.5]*64)) if name=='depth' else bytes([10,20,30,255])*64
                    file=folder/f'{100+index}-{name}.bin'; file.write_bytes(data)
                    planes.append(dict(plane=name,file=file.name,width=8,height=8,format={'source-mask':62,'depth':41}.get(name,28),sha256=hashlib.sha256(data).hexdigest()))
                self.rows.append(('run', dict(event,event='finished_frame_player_files', afterCaptureFrame=103,planes=planes)))

    def result(self):
        with patch.object(subject,'BASE',self.base):
            return subject.player_evidence(self.rows)['complete']

    def test_valid(self):self.assertTrue(self.result())
    def test_requires_both_files(self):
        self.rows.pop();self.assertFalse(self.result())
    def test_generation(self):
        next(r for _,r in self.rows if r['event']=='finished_frame_player_files')['generation']+=1
        self.assertFalse(self.result())
    def test_no_extra_material(self):
        self.rows[1][1]['additionalMaterialDraws']=1;self.assertFalse(self.result())
    def test_separated_world_required(self):
        self.rows[3][1]['playerMode']='current_source_unsegmented';self.assertFalse(self.result())
    def test_empty_mask(self):
        r=next(r for _,r in self.rows if r['event']=='finished_frame_player_files'); p=r['planes'][0]
        path=self.base/'runtime/run/player-frames'/p['file'];data=bytes(64);path.write_bytes(data);p['sha256']=hashlib.sha256(data).hexdigest()
        self.assertFalse(self.result())
    def test_mutation(self):
        file=next((self.base/'runtime/run/player-frames').glob('*-player.bin'));file.write_bytes(bytes(256));self.assertFalse(self.result())
    def test_nan_depth_with_matching_hash(self):
        r=next(r for _,r in self.rows if r['event']=='finished_frame_player_files');p=r['planes'][-1]
        path=self.base/'runtime/run/player-frames'/p['file'];data=struct.pack('<64f',*([float('nan')]*64));path.write_bytes(data);p['sha256']=hashlib.sha256(data).hexdigest()
        self.assertFalse(self.result())


if __name__=='__main__':unittest.main()
