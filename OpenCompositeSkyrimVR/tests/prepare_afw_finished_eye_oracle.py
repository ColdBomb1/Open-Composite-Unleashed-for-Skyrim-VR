"""Expose saved full-native temporal captures to the source-only replay.

Image files are hardlinked, never rewritten. Target images are CPU references
only. This adapter does not synthesize a wider view or alter game captures.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import numpy as np
from afw_finished_eye_report import texture


def renderer_transform(current, previous):
    assert current['geometryValidBits'] & 15 == 15 and previous['geometryValidBits'] & 15 == 15
    before = np.array(previous['currentVP']).reshape(4, 4, order='F')
    now = np.array(current['currentVP']).reshape(4, 4, order='F')
    shift = np.eye(4)
    shift[:3, 3] = np.array(current['cameraPosition'])-previous['cameraPosition']
    result = before @ shift @ np.linalg.inv(now)
    assert np.isfinite(result).all()
    return result


def camera_motion(depth_file, current, previous, output):
    """Offline equivalent of camera-only motion; no reference pixels involved."""
    depth = texture(depth_file, 41, '<f4')
    h, w = depth.shape
    matrix = renderer_transform(current, previous)
    vp = np.array(current['currentVP']).reshape(4, 4, order='F')
    infinity = np.dot(vp[2, :3], vp[3, :3])/np.dot(vp[3, :3], vp[3, :3])
    result = np.empty((h, w, 2), '<f2')
    # Bound intermediate memory and retain exact clear-depth sky semantics.
    for first in range(0, h, 64):
        last = min(h, first+64)
        yy, xx = np.mgrid[first:last, :w]
        u, v = (xx+.5)/w, (yy+.5)/h
        z = depth[first:last]
        positions = np.stack((2*u-1, 1-2*v, np.where(z == 1, infinity, z), np.ones_like(z)))
        clip = np.einsum('ij,jyx->iyx', matrix, positions)
        result[first:last, :, 0] = clip[0]/clip[3]*.5+.5-u
        result[first:last, :, 1] = .5-clip[1]/clip[3]*.5-v
    output.write_bytes(struct.pack('<8s7I', b'AFWTEX1', 1, 36, w, h, 34, 4, w*4)+result.tobytes())


def prepare(capture, output, history_transform='captured'):
    output.mkdir(parents=True, exist_ok=False)
    rows = []
    camera_index = {}
    for source in sorted(capture.glob('frame-*')):
        meta = json.loads((source/'manifest.json').read_text())
        for generation, eye, camera in (
                (meta['sourceGeneration'], meta['sourceEye'], meta['rendererCameras'][0]),
                (meta['targetGeneration'], meta['outputEye'], meta['rendererCameras'][1]),
                (meta['targetGeneration'], meta['currentOtherEye'], meta['rendererCameras'][2])):
            existing = camera_index.get((generation, eye))
            if existing:
                for field in ('currentVP', 'cameraPosition'):
                    assert np.array_equal(np.float32(existing[field]), np.float32(camera[field])), (generation, eye, field)
            camera_index[generation, eye] = camera
    mappings = {
        'other-color': 'current_other_eye_color',
        'other-depth': 'current_other_eye_depth',
        'other-mask': 'current_other_eye_first_person_mask',
        'other-motion': 'current_other_eye_motion_vectors',
        'other-camera-motion': 'current_other_eye_camera_motion_vectors',
        'history-color': 'source_color', 'history-depth': 'source_depth',
        'history-mask': 'source_first_person_mask',
        'history-motion': 'source_motion_vectors',
        'history-camera-motion': 'source_camera_motion_vectors',
        'target-color': 'native_target_color', 'target-depth': 'native_target_depth',
        'target-mask': 'native_target_first_person_mask',
    }
    for index, source in enumerate(sorted(capture.glob('frame-*'))):
        meta = json.loads((source/'manifest.json').read_text())
        assert meta['formatVersion'] == 9 and meta['nativeTargetFreshlyRendered']
        assert not meta['upscalerExpected']
        assert meta['sourceEye'] == meta['outputEye'] == 1-meta['currentOtherEye']
        assert meta['sourceGeneration']+1 == meta['targetGeneration']
        assert not any(meta[k] for k in ('sourceFlipV', 'nativeTargetFlipV', 'currentOtherEyeFlipV'))
        assert not any(any(meta[k]) for k in ('sourceJitterPixels', 'nativeTargetJitterPixels', 'currentOtherEyeJitterPixels'))
        cameras = meta['rendererCameras']
        assert all(c['validBits'] & 7 == 7 for c in cameras)
        # Only a consecutive same-eye renderer history transform is valid.
        assert np.array_equal(np.float32(cameras[1]['previousVP']), np.float32(cameras[0]['currentVP']))
        name = f"sample-{index}-eye-{meta['outputEye']}"
        dest = output/name
        dest.mkdir()
        files = {}
        for alias, original in mappings.items():
            path = source/(original+'.afwtex')
            os.link(path, dest/(alias+'.afw'))
            files[alias] = dict(path=str(path.resolve()), sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                               usage='CPU-reference-only' if alias.startswith('target-') else 'GPU-source')
        for alias, original in [('stereo-constants.bin', 'stereo_world_constants.bin'), ('warp-constants.bin', 'warp_constants.bin')]:
            (dest/alias).write_bytes((source/original).read_bytes())
        # Compare the old runtime's (possibly locomotion-adjusted) transform
        # with one formed from the recorded renderer origins. Both use camera
        # metadata only; the withheld target image/depth never guides the warp.
        history_matrix = np.float32(cameras[1]['cameraClipToClip'])
        if history_transform != 'captured':
            history_matrix = np.float32(renderer_transform(cameras[1], cameras[0])).ravel(order='F')
        regenerated_motion = False
        if history_transform == 'renderer-origin-motion':
            prior = camera_index.get((meta['sourceGeneration']-1, meta['sourceEye']))
            if prior:
                assert np.array_equal(np.float32(cameras[0]['previousVP']), np.float32(prior['currentVP']))
                derived = dest/'history-camera-motion-derived.afw'
                camera_motion(dest/'history-depth.afw', cameras[0], prior, derived)
                source_matrix = renderer_transform(cameras[0], prior)
                source_vp = np.array(cameras[0]['currentVP']).reshape(4, 4, order='F')
                source_infinity = np.dot(source_vp[2, :3], source_vp[3, :3])/np.dot(source_vp[3, :3], source_vp[3, :3])
                (dest/'history-camera-transform.bin').write_bytes(struct.pack('<20f', *source_matrix.ravel(), source_infinity, 0, 0, 0))
                regenerated_motion = True
        # Earlier captures do not store this renderer matrix in warp constants.
        (dest/'history-current-to-previous.bin').write_bytes(struct.pack('<16f', *history_matrix))
        for label, camera in zip(('history', 'target', 'other'), cameras):
            (dest/(label+'-camera.bin')).write_bytes(struct.pack('<16f', *camera['currentVP']))
        row = dict(name=name, source=str(source.resolve()), fullNativeColorOracle=True, historyTransform=history_transform,
                   regeneratedSourceCameraMotion=regenerated_motion,
                   sourceGeneration=meta['sourceGeneration'], targetGeneration=meta['targetGeneration'],
                   phase=meta['phase'], displayIntervalMs=(meta['nativeTargetDisplayTime']-meta['sourceDisplayTime'])/1e6,
                   files=files)
        (dest/'oracle.json').write_text(json.dumps(row, indent=2)+'\n')
        rows.append(row)
    assert rows, 'no frames'
    (output/'cases.txt').write_text('\n'.join(r['name'] for r in rows)+'\n')
    result = dict(schema=1, captures=rows, nativeTargetGPUInputs=0, performanceRepresentative=False,
                  note='Hardlinked immutable inputs. Full-native target used only by CPU scorer. Capture hitch intervals are not normal frame timings.')
    (output/'manifest.json').write_text(json.dumps(result, indent=2)+'\n')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--history-transform', choices=('captured', 'renderer-origin', 'renderer-origin-motion'), default='captured')
    args = parser.parse_args()
    result = prepare(args.capture, args.output, args.history_transform)
    print(f"Prepared {len(result['captures'])} frames; native target GPU inputs: 0")
