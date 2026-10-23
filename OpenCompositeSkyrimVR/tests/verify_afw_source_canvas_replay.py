"""Verify V96 camera computation and current-source preservation on HW/WARP."""
import argparse
import json
from pathlib import Path
import struct
import numpy as np
from audit_afw_source_canvas_capture import texture


def verify(root):
    inputs = root/'history-diagnostic-inputs/gpu-inputs'
    rows = []
    for name in (inputs/'cases.txt').read_text().splitlines():
        source = inputs/name
        current_path = root/'current-replay-hardware'/name/'finished-color.afw'
        reconstructed_current = root/'history-final-hardware'/name/'current-color.afw'
        assert current_path.read_bytes() == reconstructed_current.read_bytes(), (name, 'current projection changed')
        outputs = [texture(root/f'history-final-{device}'/name/'finished-color.afw', (28,)) for device in ('hardware', 'warp')]
        assert all(np.isin(o[:, :, 3], [0, 128, 255]).all() for o in outputs)
        row = dict(name=name, currentSourceByteIdentical=True,
                   hardwareWarpCoverageDifference=int(((outputs[0][:, :, 3] != 0) != (outputs[1][:, :, 3] != 0)).sum()))
        data = struct.unpack('<20f', (source/'history-camera-transform.bin').read_bytes())
        matrix = np.array(data[:16]).reshape(4, 4)
        depth = texture(source/'history-depth.afw', (41,))[:, :, 0]
        h, w = depth.shape
        camera_rows = []
        for device in ('hardware', 'warp'):
            actual = texture(root/f'history-final-{device}'/name/'source-camera-motion.afw', (34,))
            maximum, total, pixels = 0., 0., 0
            for start in range(0, h, 64):
                stop = min(start+64, h)
                yy, xx = np.mgrid[start:stop, :w]
                u, v = (xx+.5)/w, (yy+.5)/h
                z = depth[start:stop]
                clip = np.einsum('ij,jyx->iyx', matrix,
                                 np.stack([u*2-1, 1-v*2, np.where(z == 1, data[16], z), np.ones_like(z)]))
                expected = np.stack([clip[0]/clip[3]*.5+.5-u, .5-clip[1]/clip[3]*.5-v], axis=-1).astype('<f2')
                error = np.abs(actual[start:stop].astype('f4')-expected.astype('f4'))
                bound = np.abs(np.spacing(np.abs(expected))).astype('f4')+5e-7
                assert np.isfinite(error).all() and np.all(error <= bound), (name, device, start, float(error.max()))
                pixel_error = error*[w, h]
                maximum = max(maximum, float(pixel_error.max()))
                total += float(pixel_error.sum()); pixels += pixel_error.size
            camera_rows.append(dict(device=device, withinOneHalfFloatStepPlus5eMinus7=True,
                                    maxComponentPixelError=maximum, meanComponentPixelError=total/pixels))
        row['cameraMotion'] = camera_rows
        rows.append(row)
    assert len(rows) == 6
    result = dict(cases=rows, targetNativeGPUInputs=0, semanticHandMaskAvailable=False,
                  runtimeEligible=False, performanceRepresentative=False,
                  hardwareWarpCoverageDifference=sum(r['hardwareWarpCoverageDifference'] for r in rows))
    (root/'replay-verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    args = parser.parse_args()
    verify(args.root)
