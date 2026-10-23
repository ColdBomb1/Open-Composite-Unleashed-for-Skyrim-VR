"""Adapt audited V96 expanded sources for current-only GPU reconstruction.

Native partner images are cropped into a separate CPU-reference directory.
No partner pixels, depth, or segmentation feed reconstruction. World scale is
explicit because V96 did not record the engine's effective fVrScale. No temporal
history or hand/UI semantic validity is implied by this diagnostic.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import numpy as np
from audit_afw_source_canvas_capture import texture, projection_fov


def pose_matrix(pose):
    x, y, z, w = pose[:4]
    assert abs(x*x+y*y+z*z+w*w-1) < 1e-4
    m = np.eye(4)
    m[:3, :3] = [[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                 [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                 [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]]
    m[:3, 3] = pose[4:]
    return m


def projection_infinity(metadata):
    vp = np.array(metadata['rendererVP']).reshape(4, 4, order='F')
    return float(np.dot(vp[2, :3], vp[3, :3])/np.dot(vp[3, :3], vp[3, :3]))


def renderer_transform(current, previous):
    now = np.array(current['rendererVP']).reshape(4, 4, order='F')
    before = np.array(previous['rendererVP']).reshape(4, 4, order='F')
    shift = np.eye(4)
    origin = 'rendererPosAdjust' if 'rendererPosAdjust' in current and 'rendererPosAdjust' in previous else 'cameraPosition'
    shift[:3, 3] = np.array(current[origin])-previous[origin]
    return before @ shift @ np.linalg.inv(now)


def renderer_view_transform(source, target):
    # Renderer views are relative to per-eye world origins and use positive Z.
    # Preserve their exact baseline/rotation, converting only the view convention.
    source_view = np.array(source['rendererView']).reshape(4, 4, order='F')
    target_view = np.array(target['rendererView']).reshape(4, 4, order='F')
    shift = np.eye(4)
    shift[:3, 3] = np.array(source['rendererPosAdjust'])-target['rendererPosAdjust']
    convention = np.diag([1, 1, -1, 1])
    result = convention @ target_view @ shift @ np.linalg.inv(source_view) @ convention
    assert np.isfinite(result).all() and np.allclose(result[3], [0, 0, 0, 1])
    return result


def write_texture(path, values, fmt):
    values = np.ascontiguousarray(values)
    h, w = values.shape[:2]
    bpp = values.dtype.itemsize * (values.shape[2] if values.ndim == 3 else 1)
    with path.open('wb') as f:
        f.write(struct.pack('<8s7I', b'AFWTEX1', 1, 36, w, h, fmt, bpp, w*bpp))
        f.write(values.tobytes())


def prepare(capture, audit, output, units_per_metre, unsegmented_history=False, source_inputs=False, omit_history_mask=False, separate_player_geometry=False, history_age=1):
    assert np.isfinite(units_per_metre) and units_per_metre > 0
    audited = json.loads((audit/'audit.json').read_text())
    partial=audited.get('selection')=='completed-prefix'
    assert audited['complete'] and len(audited['frames']) in ((8,16,24) if source_inputs and partial else (16,24) if source_inputs else (24,))
    assert not source_inputs or (audited['schema'] == 98 and not unsegmented_history)
    assert not omit_history_mask or source_inputs
    assert not separate_player_geometry or (source_inputs and not omit_history_mask)
    assert history_age in (1,3) and (history_age==1 or source_inputs)
    output.mkdir(parents=True, exist_ok=False)
    gpu = output/'gpu-inputs'
    cpu = output/'cpu-reference'
    gpu.mkdir(); cpu.mkdir()
    rows = []
    # Both directions on the last complete pair in each motion window. Other
    # frames remain available for temporal work without another headset run.
    for burst in range(min(2,audited['capturedBursts']) if source_inputs else 3):
        folder = capture/f'burst-{burst}'
        done = json.loads((folder/'complete.json').read_text())
        assert done['complete'] and done['eyeFrames'] == 8
        for target_eye in range(2):
            source_dir = folder/f'frame-{6+1-target_eye}'
            target_dir = folder/f'frame-{6+target_eye}'
            source = json.loads((source_dir/'metadata.json').read_text())
            target = json.loads((target_dir/'metadata.json').read_text())
            assert source['eye'] == 1-target_eye and target['eye'] == target_eye
            assert source['displayTime'] == target['displayTime'] and source['frame'] == target['frame']
            assert source['resourceGeneration'] == target['resourceGeneration']
            assert not target['flipV'], 'canonical target orientation required by this adapter'
            actual, near, far = projection_fov(source['rendererView'], source['rendererVP'])
            assert np.max(np.abs(np.array(actual)-source['renderFov'])) < 5e-4
            transform = np.linalg.inv(pose_matrix(target['pose'])) @ pose_matrix(source['pose'])
            transform[:3, 3] *= units_per_metre
            if source_inputs:
                transform = renderer_view_transform(source, target)
            x, y, w, h = target['crop']
            sw, sh = source['sourceWidth'], source['sourceHeight']
            params = struct.pack('<24fII6f8I', *transform.ravel(), *source['renderFov'], *target['displayFov'],
                                 w, h, near, far, 0, float(source['flipV']),
                                 projection_infinity(source), projection_infinity(target),
                                 0, 1, int(np.ceil(min(sw, sh)*.02)), int(separate_player_geometry), sw, sh, 0, 0)
            assert len(params) == 160
            name = f'sample-{burst}-eye-{target_eye}'
            dest, reference = gpu/name, cpu/name
            dest.mkdir(); reference.mkdir()
            (dest/'source-canvas-params.bin').write_bytes(params)
            inputs = {}
            for label, fmt in [('color', (28, 29)), ('depth', (41,))]:
                plane = 'world' if source_inputs and label == 'color' else label
                original = source_dir/f'{plane}.afw'
                image = texture(original, fmt)
                assert image.shape[:2] == (sh, sw)
                with original.open('rb') as handle:
                    assert fmt != (28, 29) or struct.unpack('<8s7I', handle.read(36))[5] == 28
                os.link(original, dest/f'source-{label}.afw')
                with original.open('rb') as handle:
                    digest = hashlib.file_digest(handle, 'sha256').hexdigest()
                inputs[label] = dict(path=str(original.resolve()), sha256=digest)
                native = texture(target_dir/f'{plane}.afw', fmt)
                write_texture(reference/f'target-{label}.afw', native[y:y+h, x:x+w], 28 if label == 'color' else 41)
            if source_inputs:
                assert source['semanticHandMaskAvailable'] and target['semanticHandMaskAvailable']
                assert source['playerMaskStatus'] in (2, 3) and target['playerMaskStatus'] in (2, 3)
                assert not source['menuOpen'] and not target['menuOpen']
                target_mask = texture(target_dir/'player-mask.afw', (62,))
                write_texture(reference/'target-player-mask.afw', target_mask[y:y+h, x:x+w], 62)
                if separate_player_geometry:
                    os.link(source_dir/'player-mask.afw', dest/'source-player-mask.afw')
            row = dict(name=name, burst=burst, frame=source['frame'], sourceEye=source['eye'], targetEye=target_eye,
                       sourceSize=[sw, sh], targetSize=[w, h], inputs=inputs,
                       sourceMetadata=source, targetMetadata=target,
                       unitsPerMetre=units_per_metre, sourceDepthNear=near, sourceDepthFar=far)
            if unsegmented_history or source_inputs:
                # Diagnostic only: no fabricated first-person classification.
                # The GPU uses motion rejection without semantic ownership;
                # this is deliberately not eligible for runtime deployment.
                history_dir = folder/f'frame-{6-2*history_age+target_eye}'
                history = json.loads((history_dir/'metadata.json').read_text())
                assert history['eye']==target_eye and history['frame']==target['frame']-history_age
                assert history['resourceGeneration']==target['resourceGeneration'] and not history['flipV']
                if history_age==1:
                    prior = json.loads((folder/f'frame-{2+target_eye}'/'metadata.json').read_text())
                    assert prior['eye']==target_eye and prior['frame']+1==history['frame']
                    assert prior['resourceGeneration']==history['resourceGeneration'] and not prior['flipV']
                else:
                    # The oldest captured image still records the preceding
                    # camera. Derive camera-only motion from that witness; no
                    # unrecorded image or guessed previous pose is invented.
                    prior=dict(rendererVP=history['rendererPreviousVP'],rendererPosAdjust=history['rendererPreviousPosAdjust'],
                               scope='recorded previous camera only; no previous image')
                hw, hh = history['sourceWidth'], history['sourceHeight']
                crop_matrix = np.eye(4)
                crop_matrix[0, 0] = target['sourceWidth']/w
                crop_matrix[1, 1] = target['sourceHeight']/h
                crop_matrix[0, 3] = (target['sourceWidth']-2*x-w)/w
                crop_matrix[1, 3] = (2*y+h-target['sourceHeight'])/h
                forward = crop_matrix @ np.linalg.inv(renderer_transform(target, history))
                old = list(struct.unpack('<24fII6f8I', params))
                old[:16] = forward.ravel()
                old[16:20] = history['renderFov']
                old[30] = projection_infinity(history)
                old[32] = 1
                old[34], old[36], old[37] = int(np.ceil(min(hw, hh)*.02)), hw, hh
                history_params = 'source-inputs-history-params.bin' if source_inputs else 'unsegmented-history-params.bin'
                (dest/history_params).write_bytes(struct.pack('<24fII6f8I', *old))
                motion_transform = renderer_transform(history, prior)
                (dest/'history-camera-transform.bin').write_bytes(struct.pack('<20f', *motion_transform.ravel(), projection_infinity(history), 0, 0, 0))
                for label in ('color', 'depth', 'motion'):
                    plane = 'world' if source_inputs and label == 'color' else label
                    os.link(history_dir/f'{plane}.afw', dest/f'history-{label}.afw')
                if source_inputs:
                    assert history['semanticHandMaskAvailable'] and history['playerMaskStatus'] in (2, 3)
                    if not omit_history_mask:
                        os.link(history_dir/'player-mask.afw', dest/'history-player-mask.afw')
                row.update(historyMetadata=history, previousHistoryMetadata=prior,
                           historyAgeFrames=history_age,
                           historyIntervalMs=(target['displayTime']-history['displayTime'])/1e6,
                           historyMode=('separated world with observed-player-lighting rejection' if source_inputs and not omit_history_mask
                                        else 'unsegmented diagnostic: no player ownership gate'))
            (reference/'metadata.json').write_text(json.dumps(row, indent=2)+'\n')
            rows.append(row)
    (gpu/'cases.txt').write_text('\n'.join(row['name'] for row in rows)+'\n')
    manifest = dict(schema=98 if source_inputs else 96, cases=rows, targetNativeGPUInputs=0, temporalHistoryEnabled=unsegmented_history or source_inputs,
                    semanticHandMaskAvailable=source_inputs and not omit_history_mask, unitsPerMetre=units_per_metre,
                    worldUISeparated=source_inputs, historyMaskOmittedControl=omit_history_mask,
                    separatePlayerGeometry=separate_player_geometry,
                    semanticMaskScope='observed-player-lighting' if source_inputs else None,
                    runtimeEligible=False, unsegmentedHistoryDiagnostic=unsegmented_history,
                    worldScaleProvenance=('recorded renderer per-eye origins and views' if source_inputs else 'explicit caller value; not recorded in V96 capture'),
                    performanceRepresentative=False, captureComplete=audited.get('captureComplete',True),
                    selection=audited.get('selection','full'), captureFailure=audited.get('captureFailure'))
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    print(f'Prepared {len(rows)} source cases; source inputs={source_inputs}; history diagnostic={unsegmented_history}; native target files are CPU-only.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('audit', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--units-per-metre', type=float, required=True)
    parser.add_argument('--unsegmented-history-diagnostic', action='store_true',
                        help='Offline motion-only history experiment; missing ownership masks prevent live acceptance')
    parser.add_argument('--source-inputs', action='store_true', help='V98 gameplay: separated world and recorded historical player mask')
    parser.add_argument('--omit-history-mask-control', action='store_true', help='V98 offline comparison only: withhold history player mask')
    parser.add_argument('--separate-player-geometry', action='store_true', help='Exclude current player pixels from world reconstruction; requires a separate animated geometry layer')
    parser.add_argument('--history-age',type=int,choices=(1,3),default=1,help='Older same-eye source for bounded-history experiments')
    args = parser.parse_args()
    prepare(args.capture, args.audit, args.output, args.units_per_metre, args.unsegmented_history_diagnostic, args.source_inputs, args.omit_history_mask_control, args.separate_player_geometry,args.history_age)
