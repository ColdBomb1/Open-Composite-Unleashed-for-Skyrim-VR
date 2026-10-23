"""Small synthetic bundles exercise the read-only recording validator."""
import json
from pathlib import Path
import struct
import tempfile
import unittest
from afw_validate_temporal_capture import INPUTS, OUTPUTS, UPSCALE, header, validate


class CaptureValidationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='afw-capture-test-')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        matrix = [float(i % 5 == 0) for i in range(16)]
        camera = dict(validBits=7, geometryValidBits=15, currentVP=matrix, previousVP=matrix,
                      cameraClipToClip=matrix, view=matrix, actorPosition=[0]*3,
                      cameraPosition=[0]*3, originDelta=[0]*3)
        raw = struct.pack('<8s7I', b'AFWTEX1\0', 1, 36, 2, 2, 28, 4, 8) + bytes(16)
        entries = []
        for i in range(16):
            folder = self.root / f'frame-{i:03}'
            folder.mkdir()
            eye, gen = i % 2, 100+i
            m = dict(formatVersion=9, outputEye=eye, sourceEye=eye, currentOtherEye=1-eye,
                     targetGeneration=gen, sourceGeneration=gen-1, nativeTargetFreshlyRendered=True,
                     phase='pre' if i < 8 else 'motion', sourceDisplayTime=gen-1,
                     nativeTargetDisplayTime=gen, sourceHasFirstPersonMask=True,
                     nativeTargetHasFirstPersonMask=True, currentOtherEyeHasFirstPersonMask=True,
                     sourceJitterPixels=[0, 0], nativeTargetJitterPixels=[0, 0],
                     currentOtherEyeJitterPixels=[0, 0], rendererCameras=[camera]*3)
            m['upscalerDispatches'] = [dict(eye=e, valid=True, dispatchOK=1, kind=1, handleIndex=e,
                 generation=gen, temporalAFW=int(e == eye), presentBits=31, jitterPixels=[0, 0],
                 mvScale=[2, 2], deltaTimeMs=13.3, featureFlags=8, reset=0,
                 renderSize=[2, 2], outputSize=[2, 2]) for e in range(2)]
            (folder/'manifest.json').write_text(json.dumps(m))
            for stem in INPUTS + OUTPUTS + [f'upscale_eye{e}_{n}' for e in range(2) for n in UPSCALE]:
                (folder/f'{stem}.afwtex').write_bytes(raw)
            for stem in ('warp_constants', 'stereo_world_constants', 'stereo_body_constants'):
                (folder/f'{stem}.bin').write_bytes(bytes(496))
            entries.append(dict(folder=folder.name, valid=True, generation=gen, outputEye=eye))
        self.seq = dict(formatVersion=9, complete=True, opaqueUpscalerInitialHistoryCaptured=False, frames=entries)
        self.save_sequence()
        for name in ('warp_shader.hlsl', 'stereo_shader.hlsl'):
            (self.root/name).write_text('// fixture')

    def save_sequence(self):
        (self.root/'sequence_manifest.json').write_text(json.dumps(self.seq))

    def mutate(self, update):
        p = self.root/'frame-009/manifest.json'
        m = json.loads(p.read_text()); update(m); p.write_text(json.dumps(m))

    def test_valid(self):
        self.assertEqual(validate(self.root)['frames'], 16)

    def make_afw_only(self):
        self.seq['recorderRevision'] = 3; self.save_sequence()
        for folder in self.root.glob('frame-*'):
            p = folder/'manifest.json'; m = json.loads(p.read_text())
            m.update(upscalerExpected=False, playerMaskContract='lighting-player-v1')
            m['upscalerDispatches'] = [dict(eye=e, valid=False, dispatchOK=0, presentBits=0) for e in range(2)]
            p.write_text(json.dumps(m))

    def test_afw_only_explicit(self):
        self.make_afw_only()
        result = validate(self.root)
        self.assertEqual(result['upscalerModes'], ['none'])
        self.assertEqual(result['dlssFeatureFlags'], [])

    def test_afw_only_rejects_stale_upscaler(self):
        self.make_afw_only()
        self.mutate(lambda m: m['upscalerDispatches'][0].update(presentBits=1))
        with self.assertRaisesRegex(ValueError, 'unexpected upscaler'):
            validate(self.root)

    def test_new_recorder_requires_mask_contract(self):
        self.make_afw_only()
        self.mutate(lambda m: m.update(playerMaskContract='depth-heuristic'))
        with self.assertRaisesRegex(ValueError, 'unverified player-mask'):
            validate(self.root)

    def test_new_recorder_requires_explicit_upscaler_mode(self):
        self.make_afw_only()
        self.mutate(lambda m: m.pop('upscalerExpected'))
        with self.assertRaisesRegex(ValueError, 'upscaler mode'):
            validate(self.root)

    def test_player_routing_constants(self):
        for folder in self.root.glob('frame-*'):
            for stem in ('warp_constants', 'stereo_world_constants', 'stereo_body_constants'):
                (folder/f'{stem}.bin').write_bytes(bytes(496) + struct.pack('<4f', 1, 1, 0, 0))
        self.assertEqual(validate(self.root)['frames'], 16)

    def test_invalid_player_routing_constants(self):
        (self.root/'frame-000/warp_constants.bin').write_bytes(bytes(496) + struct.pack('<4f', 2, 1, 0, 0))
        with self.assertRaisesRegex(ValueError, 'player-mask flags'):
            validate(self.root)

    def test_short_full_resolution_burst(self):
        self.seq.update(preMotionFrames=4, plannedFrameCount=8, recorderRevision=2)
        self.seq['frames'] = self.seq['frames'][:8]
        for i in range(4, 8):
            p = self.root/f'frame-{i:03}/manifest.json'
            m = json.loads(p.read_text()); m['phase'] = 'motion'
            p.write_text(json.dumps(m))
        self.save_sequence()
        result = validate(self.root)
        self.assertEqual((result['frames'], result['preMotionFrames']), (8, 4))
        self.assertEqual(result['renderSize'], (2, 2))  # no spatial downsampling

    def test_insufficient_motion_frames(self):
        self.seq.update(preMotionFrames=8, frames=self.seq['frames'][:10])
        self.save_sequence()
        with self.assertRaisesRegex(ValueError, 'pre-motion length'):
            validate(self.root)

    def test_truncated_burst(self):
        self.seq['plannedFrameCount'] = 18; self.save_sequence()
        with self.assertRaisesRegex(ValueError, 'truncated burst'):
            validate(self.root)

    def test_phase_mismatch(self):
        self.seq['preMotionFrames'] = 4; self.save_sequence()
        with self.assertRaisesRegex(ValueError, 'phase'):
            validate(self.root)

    def test_incomplete(self):
        self.seq['complete'] = False; self.save_sequence()
        with self.assertRaisesRegex(ValueError, 'incomplete'):
            validate(self.root)

    def test_bad_history(self):
        self.mutate(lambda m: m['upscalerDispatches'][0].update(handleIndex=2))
        with self.assertRaisesRegex(ValueError, 'history handle'):
            validate(self.root)

    def test_wrong_generation(self):
        self.mutate(lambda m: m.update(sourceGeneration=99))
        with self.assertRaisesRegex(ValueError, 'history age'):
            validate(self.root)

    def test_missing_camera(self):
        self.mutate(lambda m: m['rendererCameras'][1].update(validBits=3))
        with self.assertRaisesRegex(ValueError, 'camera metadata'):
            validate(self.root)

    def test_missing_mask(self):
        self.mutate(lambda m: m.update(sourceHasFirstPersonMask=False))
        with self.assertRaisesRegex(ValueError, 'first-person mask'):
            validate(self.root)

    def test_missing_output(self):
        (self.root/'frame-009/upscale_eye0_output.afwtex').unlink()
        with self.assertRaises(OSError):
            validate(self.root)

    def test_truncated_texture(self):
        p = self.root/'frame-000/warped_output.afwtex'
        p.write_bytes(p.read_bytes()[:-1])
        with self.assertRaisesRegex(ValueError, 'truncated'):
            header(p)

    def test_path_escape(self):
        self.seq['frames'][0]['folder'] = '..'; self.save_sequence()
        with self.assertRaisesRegex(ValueError, 'escapes'):
            validate(self.root)


if __name__ == '__main__':
    unittest.main()
