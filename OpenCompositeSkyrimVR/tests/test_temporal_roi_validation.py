"""Check ROI metadata against actual payloads produced by OCUTemporalCaptureTest."""
import json
from pathlib import Path
import shutil
import sys
import tempfile
from validate_native_temporal_capture import validate
from prepare_native_temporal_replay import prepare


def run(gpu_root):
    with tempfile.TemporaryDirectory(prefix='ocu-roi-validation-') as temp:
        root=Path(temp)
        frames=[]
        identity=[1 if i%5==0 else 0 for i in range(16)]
        for i in range(8):
            folder=root/f'frame-{i:03}';folder.mkdir()
            frames.append(dict(folder=folder.name,generation=100+i,eyeBits=3))
            for eye in range(2):
                for name in ['color','depth','motion','raw_motion','output']:
                    filename=f'eye-{eye}-{name}.afwtex'
                    shutil.copyfile(gpu_root/'roi'/'frame-000'/filename,folder/filename)
                original=json.loads((gpu_root/'roi'/'frame-000'/f'eye-{eye}.json').read_text())['dispatch']
                p=dict(renderSize=[5,3],outputSize=[7,5],jitterPixels=[0,0],motionScale=[5,3],
                       view=identity,currentVP=identity,previousVP=identity,currentOrigin=[0,0,0],previousOrigin=[0,0,0],
                       nearZ=1,farZ=1000,fovY=1,deltaTimeMs=14,preExposure=1,reset=False,motionContainsJitter=False,
                       hasMask=False,captureRegions=original['captureRegions'])
                (folder/f'eye-{eye}.json').write_text(json.dumps(dict(generation=100+i,eye=eye,dispatch=p)))
        top=dict(type='ocu-native-temporal-roi',formatVersion=1,complete=True,error='',afwEnabled=False,
                 initialOpaqueHistoryCaptured=False,fullFrameReplaySupported=False,provider='dlss',plannedFrames=8,frames=frames)
        (root/'sequence_manifest.json').write_text(json.dumps(top))
        def rejects(action):
            try:action()
            except (ValueError,KeyError):return
            raise AssertionError('Invalid or unsupported ROI data accepted')
        result=validate(root,allow_roi=True)
        assert result['regionCapture'] and result['eyeEvaluations']==16
        rejects(lambda:validate(root))
        rejects(lambda:prepare(root,root/'unsupported-full-replay.txt'))
        meta=root/'frame-003'/'eye-0.json';saved=meta.read_text();m=json.loads(saved)
        m['dispatch']['captureRegions']['output'][0]+=1;meta.write_text(json.dumps(m))
        rejects(lambda:validate(root,allow_roi=True))
        meta.write_text(saved)
        m=json.loads(saved);m['dispatch']['captureRegions']['input'][0]=5;meta.write_text(json.dumps(m))
        rejects(lambda:validate(root,allow_roi=True))
        meta.write_text(saved)
        payload=root/'frame-003'/'eye-0-color.afwtex';payload.write_bytes(payload.read_bytes()[:-1])
        rejects(lambda:validate(root,allow_roi=True))
        print('PASS: GPU-produced ROI payloads, asymmetric eye crops, explicit opt-in, full-frame replay refusal, mapping/bounds/truncation rejection')


if __name__=='__main__':run(Path(sys.argv[1]))
