"""Validate V96's real expanded producer before using its pixels in a replay.

This is a capture integrity/coverage gate, not a performance report. Color is
postprocessed native color including UI; no semantic hand mask is invented.
"""
import argparse
import json
from pathlib import Path
import struct
import numpy as np
from PIL import Image


def texture(path, formats):
    with path.open('rb') as f:
        magic, version, header, w, h, fmt, bpp, row = struct.unpack('<8s7I', f.read(36))
    assert magic == b'AFWTEX1\0' and version == 1 and header == 36
    assert fmt in formats and bpp == (1 if fmt == 62 else 4) and row == w*bpp
    assert path.stat().st_size == 36 + row*h
    dtype, channels = ('<f4', 1) if fmt == 41 else ('<f2', 2) if fmt == 34 else ('u1', 1 if fmt == 62 else 4)
    return np.memmap(path, dtype=dtype, mode='r', offset=36, shape=(h, w, channels))


def projection_fov(view, vp):
    projection = np.array(vp).reshape(4, 4, order='F') @ np.linalg.inv(np.array(view).reshape(4, 4, order='F'))
    assert np.isfinite(projection).all()
    # Skyrim's renderer view has positive forward Z (OpenXR has negative Z).
    sign = projection[3, 2]
    assert abs(abs(sign)-1) < 1e-3
    x, y = projection[0, 0], projection[1, 1]
    assert x > 0 and y > 0
    actual = [(-1-projection[0, 2]/sign)/x, (1-projection[0, 2]/sign)/x,
              (1-projection[1, 2]/sign)/y, (-1-projection[1, 2]/sign)/y]
    a, b = projection[2, 2]/sign, projection[2, 3]
    return actual, float(-b/a), float(b/(1-a))


def audit(root, output, bursts=3, completed_prefix=False):
    assert bursts in (1,2,3) and (bursts != 1 or completed_prefix)
    failure = (root/'failure.txt').read_text().strip() if (root/'failure.txt').exists() else None
    assert completed_prefix or not failure, 'capture failed; use explicit completed-prefix selection for offline evidence'
    output.mkdir(parents=True, exist_ok=False)
    rows, thumbs = [], []
    for burst in range(bursts):
        folder = root/f'burst-{burst}'
        done = json.loads((folder/'complete.json').read_text())
        assert done['complete'] and done['eyeFrames'] == 8 and done['nativeReferenceOnly']
        previous = None
        for index in range(8):
            frame = folder/f'frame-{index}'
            m = json.loads((frame/'metadata.json').read_text())
            assert m['schema'] in (96, 98) and m['eye'] == index % 2
            assert m['finishedColorIncludesUI']
            if m['schema'] == 96:
                assert not m['semanticHandMaskAvailable']
            if previous:
                assert m['resourceGeneration'] == previous['resourceGeneration']
                assert m['frame'] == previous['frame']+(index % 2 == 0)
                if index % 2:
                    assert m['displayTime'] == previous['displayTime']
                else:
                    assert m['displayTime'] > previous['displayTime']
            color = texture(frame/'color.afw', (28, 29))
            depth = texture(frame/'depth.afw', (41,))[:, :, 0]
            motion = texture(frame/'motion.afw', (34,))
            h, w = color.shape[:2]
            assert depth.shape == motion.shape[:2] == (h, w) == (m['sourceHeight'], m['sourceWidth'])
            x, y, cw, ch = m['crop']
            assert 0 <= x < x+cw <= w and 0 <= y < y+ch <= h
            left, right, up, down = m['renderFov']
            crop_fov = [left+(right-left)*x/w, left+(right-left)*(x+cw)/w,
                        up-(up-down)*y/h, up-(up-down)*(y+ch)/h]
            assert np.allclose(crop_fov, m['displayFov'], atol=2e-5, rtol=0), 'crop does not preserve display FOV'
            if 'nativeFov' in m:
                # R3: actual app allocation can scale the recommendation. The
                # integer crop rounds outward by less than one source pixel;
                # its submitted FOV must preserve all native display rays.
                native = np.array(m['nativeFov'])
                outward = (np.array(crop_fov)-native)*[-1, 1, 1, -1]
                texel = np.array([(right-left)/w]*2+[(up-down)/h]*2)
                assert np.all(outward >= -2e-5) and np.all(outward <= texel+2e-5), 'native crop coverage changed'
            actual, near, far = projection_fov(m['rendererView'], m['rendererVP'])
            renderer_error = float(np.max(np.abs(np.array(actual)-m['renderFov'])))
            assert renderer_error < 5e-4, ('engine did not use expanded projection', actual, m['renderFov'])
            assert np.isfinite(depth).all() and ((depth >= 0) & (depth <= 1)).all()
            assert np.any((depth > 0) & (depth < 1)), 'empty/clear depth capture'
            outside = np.ones((h, w), dtype=bool)
            storage_y = h-y-ch if m['flipV'] else y
            outside[storage_y:storage_y+ch, x:x+cw] = False
            pixels = color[:, :, :3]
            row = dict(burst=burst, eye=m['eye'], frame=m['frame'], source=[w, h], crop=m['crop'],
                       sourcePixelRatio=w*h/(cw*ch), rendererFovError=renderer_error,
                       rendererNear=near, rendererFar=far, menuOpen=m['menuOpen'],
                       nonblackOverscanPercent=float(np.mean(np.any(pixels[outside] != 0, axis=-1))*100),
                       finiteOverscanDepthPercent=float(np.mean(depth[outside] < 1)*100),
                       finiteMotionPercent=float(np.mean(np.isfinite(motion).all(axis=-1))*100))
            rows.append(row)
            if m['schema'] == 98:
                assert m['separateWorldUIAvailable'] and m['menuOpen'] == (burst == 2)
                assert m['playerMaskCoverageScope'] == 'observed-player-lighting'
                for key, length in [('rendererPreviousVP', 16), ('rendererPosAdjust', 3), ('rendererPreviousPosAdjust', 3)]:
                    assert len(m[key]) == length and np.isfinite(m[key]).all()
                world = texture(frame/'world.afw', (28, 29))
                ui = texture(frame/'ui.afw', (28, 29))
                assert world.shape == ui.shape == color.shape
                # Compare RGB only: alpha is transmittance, not coverage.
                peak, bad = 0., 0
                for y0 in range(0, h, 128):
                    u = np.asarray(ui[y0:y0+128], dtype=np.float32)
                    expected = np.minimum(255, u[:, :, :3] + world[y0:y0+128, :, :3] * (u[:, :, 3:4]/255))
                    residual = np.abs(expected - color[y0:y0+128, :, :3])
                    peak = max(peak, float(residual.max()))
                    bad += int(np.any(residual > 1.1, axis=2).sum())
                row.update(worldUIBlendMaxError=peak, worldUIBlendBadPixels=bad)
                assert bad == 0, ('source layers do not explain submitted color', row)
                if m['semanticHandMaskAvailable']:
                    mask = texture(frame/'player-mask.afw', (62,))[:, :, 0]
                    assert mask.shape == (h, w) and np.isin(mask, [0, 255]).all()
                    assert m['playerMaskStatus'] in (2, 3), 'incomplete semantic collection'
                    row['playerLightingMaskPixels'] = int(np.count_nonzero(mask))
                else:
                    assert burst == 2 and not (frame/'player-mask.afw').exists()
                    row['playerLightingMaskPixels'] = None
            if index >= 6:
                full = Image.fromarray(np.asarray(pixels))
                if m['flipV']:
                    full = full.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
                crop = full.crop((x, y, x+cw, y+ch))
                full.thumbnail((480, 360)); crop.thumbnail((360, 360))
                thumbs.append((full.copy(), crop.copy()))
            previous = m
    sheet = Image.new('RGB', (840, 360*len(thumbs)), '#202020')
    for i, (full, crop) in enumerate(thumbs):
        sheet.paste(full, (0, i*360)); sheet.paste(crop, (480, i*360))
    sheet.save(output/'source-and-display.png')
    result = dict(schema=m['schema'], complete=True, capturedBursts=bursts, frames=rows, performanceRepresentative=False,
                  selection='completed-prefix' if completed_prefix else 'full',
                  captureComplete=not completed_prefix and not failure, captureFailure=failure,
                  sourceOnlyWarpValidated=False, semanticMaskScope='observed-player-lighting' if m['schema'] == 98 else None,
                  scope='expanded native producer, exact crop, raw depth/motion/camera integrity')
    (output/'audit.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(dict(complete=True, eyeFrames=len(rows), output=str(output))))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--bursts', type=int, choices=(1,2,3), default=3)
    parser.add_argument('--completed-prefix', action='store_true', help='Audit only committed windows of an interrupted capture; does not certify the full run')
    args = parser.parse_args()
    audit(args.capture, args.output, args.bursts, args.completed_prefix)
