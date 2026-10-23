"""Check V96 raw motion units against renderer camera motion, without an oracle.

The capture's motionUVSpace='packed-stereo' describes texture storage incorrectly
as vector units. Installed Common/MotionBlur.hlsli returns per-eye UV motion:
float2(-.5,.5) * (currentNDC-previousNDC). Do not double X after eye extraction.
NiCamera origins are used as recorded; no field is fitted to the image data.
"""
import argparse
import json
from pathlib import Path
import numpy as np
from audit_afw_source_canvas_capture import texture
from prepare_afw_source_canvas_replay import projection_infinity, renderer_transform


def audit(capture, output):
    rows = []
    for burst in range(3):
        for eye in range(2):
            for index in (2, 4, 6):
                folder = capture/f'burst-{burst}'/f'frame-{index+eye}'
                m = json.loads((folder/'metadata.json').read_text())
                previous = json.loads((folder.parent/f'frame-{index+eye-2}'/'metadata.json').read_text())
                assert previous['eye'] == m['eye'] and previous['frame']+1 == m['frame']
                assert previous['resourceGeneration'] == m['resourceGeneration']
                assert not m['flipV'] and not previous['flipV']
                matrix = renderer_transform(m, previous)
                z = texture(folder/'depth.afw', (41,))[4::8, 4::8, 0]
                h, w = m['sourceHeight'], m['sourceWidth']
                yy, xx = np.mgrid[4:h:8, 4:w:8]
                uv = np.stack(((xx+.5)/w, (yy+.5)/h), axis=-1)
                positions = np.stack((uv[:, :, 0]*2-1, 1-uv[:, :, 1]*2,
                                      np.where(z == 1, projection_infinity(m), z), np.ones_like(z)))
                clip = np.einsum('ij,jyx->iyx', matrix, positions)
                camera = np.stack((clip[0]/clip[3]*.5+.5, .5-clip[1]/clip[3]*.5), axis=-1)-uv
                game = texture(folder/'motion.afw', (34,))[4::8, 4::8].astype('f8')
                error = np.linalg.norm((game-camera)*[w, h], axis=-1)
                movement = np.linalg.norm(camera*[w, h], axis=-1)
                accepted = error**2 <= np.maximum(.25, .0025*movement**2)
                # Wrong legacy interpretation is retained as an explicit control.
                doubled = np.linalg.norm((game*[2, 1]-camera)*[w, h], axis=-1)
                row = dict(burst=burst, eye=eye, frame=m['frame'], samplePixels=int(z.size),
                           intervalMs=(m['displayTime']-previous['displayTime'])/1e6,
                           rawResidualPixelsP50P90P99=np.quantile(error, [.5, .9, .99]).tolist(),
                           doubledXResidualPixelsP50P90P99=np.quantile(doubled, [.5, .9, .99]).tolist(),
                           staticThresholdAcceptedPercent=float(100*accepted.mean()))
                rows.append(row)
                print(burst, eye, index, np.round(row['rawResidualPixelsP50P90P99'], 4), round(row['staticThresholdAcceptedPercent'], 2))
    output.write_text(json.dumps(dict(schema=96, transitions=rows, samplingStride=8,
                         vectorUVSpace='per-eye', textureStorage='packed-stereo before capture eye extraction',
                         nativeTargetInputs=0,
                         limitations='No semantic labels. Residuals include moving geometry, origin approximation and half-float quantization; low residual is not proof of hand or UI ownership.'), indent=2)+'\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    audit(args.capture, args.output)
