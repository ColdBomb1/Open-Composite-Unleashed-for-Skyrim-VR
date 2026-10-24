import json
from pathlib import Path
import struct
import tempfile
import unittest
from validate_native_temporal_capture import validate

class NativeCaptureValidationTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup);self.root=Path(self.tmp.name)
        identity=[float(i%5==0) for i in range(16)]
        self.params=dict(renderSize=[2,2],outputSize=[2,2],jitterPixels=[.25,-.125],motionScale=[2,2],
            view=identity,currentVP=identity,previousVP=identity,currentOrigin=[0,0,0],previousOrigin=[0,0,0],
            nearZ=1,farZ=1000,fovY=1,deltaTimeMs=11,preExposure=1,reset=False,motionContainsJitter=False,hasMask=False)
        frames=[]
        for i in range(8):
            folder=self.root/f'frame-{i:03}';folder.mkdir()
            frames.append(dict(folder=folder.name,generation=i+100,eyeBits=3))
            for eye in range(2):
                (folder/f'eye-{eye}.json').write_text(json.dumps(dict(generation=i+100,eye=eye,dispatch=self.params)))
                for name,fmt in [('color',28),('depth',41),('motion',34),('raw_motion',34),('output',28)]:
                    (folder/f'eye-{eye}-{name}.afwtex').write_bytes(struct.pack('<8s7I',b'AFWTEX1\0',1,36,2,2,fmt,4,8)+bytes(16))
        self.top=dict(type='ocu-native-temporal',formatVersion=1,provider='dlss',complete=True,error='',
            initialOpaqueHistoryCaptured=False,afwEnabled=False,plannedFrames=8,frames=frames)
        self.save()
    def save(self): (self.root/'sequence_manifest.json').write_text(json.dumps(self.top))
    def test_dlss_and_fsr(self):
        self.assertEqual(validate(self.root)['eyeEvaluations'],16)
        self.top['provider']='fsr';self.save();self.assertEqual(validate(self.root)['provider'],'fsr')
    def test_missing_raw_motion(self):
        (self.root/'frame-002/eye-1-raw_motion.afwtex').unlink()
        with self.assertRaises(OSError):validate(self.root)
    def test_partial_payload(self):
        p=self.root/'frame-004/eye-0-color.afwtex';p.write_bytes(p.read_bytes()[:-1])
        with self.assertRaisesRegex(ValueError,'truncated payload'):validate(self.root)
    def test_wrong_eye(self):
        p=self.root/'frame-002/eye-1.json';m=json.loads(p.read_text());m['eye']=0;p.write_text(json.dumps(m))
        with self.assertRaisesRegex(ValueError,'eye/frame mismatch'):validate(self.root)
    def test_missing_stereo_pair(self):
        self.top['frames'][3]['eyeBits']=1;self.save()
        with self.assertRaisesRegex(ValueError,'missing stereo eye'):validate(self.root)
    def test_nonconsecutive(self):
        self.top['frames'][3]['generation']+=1;self.save()
        with self.assertRaisesRegex(ValueError,'nonconsecutive'):validate(self.root)
    def test_no_partial_capture_success(self):
        self.top['complete']=False;self.save()
        with self.assertRaisesRegex(ValueError,'incomplete'):validate(self.root)
    def test_initial_history_claim(self):
        self.top['initialOpaqueHistoryCaptured']=True;self.save()
        with self.assertRaisesRegex(ValueError,'unsupported history'):validate(self.root)

    def replay_fixture(self):
        for folder in self.root.glob('frame-*'):
            for eye in range(2):
                path=folder/f'eye-{eye}.json';data=json.loads(path.read_text())
                data['dispatch'].update(dlssPreset=1,dlssModel=11,highDynamicRange=False,
                    depthInverted=False,sharpness=0,featureFlags=66,outputSize=[4,4])
                path.write_text(json.dumps(data))
                (folder/f'eye-{eye}-output.afwtex').write_bytes(
                    struct.pack('<8s7I',b'AFWTEX1\0',1,36,4,4,28,4,16)+bytes(64))

    def test_replay_preserves_balanced_and_dimensions(self):
        from prepare_native_temporal_replay import prepare
        self.replay_fixture();dest=self.root/'replay/jobs.txt';prepare(self.root,dest)
        lines=dest.read_text().splitlines()
        self.assertEqual(lines[0],'OCU_NATIVE_REPLAY 2 1')
        self.assertEqual(lines[1].split()[:6],['0','0','2','2','4','4'])
        self.assertEqual(len(lines),17)

    def test_replay_rejects_quality_change_with_same_dimensions(self):
        from prepare_native_temporal_replay import prepare
        self.replay_fixture();path=self.root/'frame-004/eye-1.json'
        data=json.loads(path.read_text());data['dispatch']['dlssPreset']=0;path.write_text(json.dumps(data))
        with self.assertRaisesRegex(ValueError,'quality preset changed'):
            prepare(self.root,self.root/'replay/jobs.txt')

if __name__=='__main__':unittest.main()
