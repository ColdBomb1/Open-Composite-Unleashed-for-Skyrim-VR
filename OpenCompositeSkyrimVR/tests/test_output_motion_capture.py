"""Capture schema/replay safety for the two different motion grids."""
import json
from pathlib import Path
import struct
import tempfile
import unittest

from prepare_native_temporal_replay import prepare
from validate_native_temporal_capture import validate


def fixture(root, high=True, roi=False):
    frames = []
    for frame in range(8):
        folder = root/f'frame-{frame:03}'
        folder.mkdir()
        frames.append(dict(folder=folder.name, generation=frame+10, eyeBits=3))
        for eye in range(2):
            p = dict(renderSize=[6, 4], outputSize=[10, 7], jitterPixels=[0., 0.],
                     motionScale=[10, 7] if high else [6, 4], motionContainsJitter=False,
                     reset=False, featureFlags=64 if high else 66, nearZ=13., farZ=10000.,
                     fovY=1.7, deltaTimeMs=16., preExposure=1., hasMask=False,
                     highDynamicRange=False, depthInverted=False, sharpness=0.,
                     dlssPreset=1, dlssModel=11, currentOrigin=[0., 0., 0.],
                     previousOrigin=[0., 0., 0.], view=[0.]*16,
                     currentVP=[0.]*16, previousVP=[0.]*16)
            if high:
                p.update(motionAtOutputResolution=True, motionSize=[10, 7])
            if roi:
                p['captureRegions'] = dict(input=[1, 1, 3, 2], output=[1, 1, 6, 5])
            (folder/f'eye-{eye}.json').write_text(json.dumps(dict(generation=frame+10, eye=eye, dispatch=p)))
            for name, fmt in [('color', 28), ('depth', 41), ('motion', 34), ('raw_motion', 34), ('output', 28)]:
                out = name == 'output' or (name == 'motion' and high)
                w, h = ([6, 5] if out else [3, 2]) if roi else ([10, 7] if out else [6, 4])
                (folder/f'eye-{eye}-{name}.afwtex').write_bytes(
                    struct.pack('<8s7I', b'AFWTEX1\0', 1, 36, w, h, fmt, 4, w*4)+bytes(w*h*4))
    (root/'sequence_manifest.json').write_text(json.dumps(dict(
        type='ocu-native-temporal-roi' if roi else 'ocu-native-temporal', formatVersion=1,
        fullFrameReplaySupported=not roi, complete=True, afwEnabled=False,
        initialOpaqueHistoryCaptured=False, provider='dlss', plannedFrames=8, frames=frames)))


class OutputMotionCapture(unittest.TestCase):
    def test_full_and_replay(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp); fixture(root)
            self.assertEqual(validate(root)['eyeEvaluations'], 16)
            prepare(root, root/'jobs.txt')
            self.assertEqual(json.loads((root/'jobs.json').read_text())['requiredReplayVariant'], 'direct-highmv')
            path = root/'frame-000/eye-0.json'
            data = json.loads(path.read_text()); data['dispatch']['featureFlags'] = 66
            path.write_text(json.dumps(data))
            with self.assertRaisesRegex(ValueError, 'flag disagrees'):
                validate(root)

    def test_roi_grid_and_replay_refusal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp); fixture(root, roi=True)
            self.assertTrue(validate(root, allow_roi=True)['regionCapture'])
            with self.assertRaises(ValueError):
                prepare(root, root/'jobs.txt')
            motion = root/'frame-000/eye-0-motion.afwtex'
            motion.write_bytes((root/'frame-000/eye-0-raw_motion.afwtex').read_bytes())
            with self.assertRaisesRegex(ValueError, 'motion dimensions'):
                validate(root, allow_roi=True)

    def test_legacy_render_grid_compatibility(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp); fixture(root, high=False)
            self.assertEqual(validate(root)['eyeEvaluations'], 16)
            prepare(root, root/'jobs.txt')
            self.assertEqual(json.loads((root/'jobs.json').read_text())['requiredReplayVariant'], 'normal')


if __name__ == '__main__':
    unittest.main()
