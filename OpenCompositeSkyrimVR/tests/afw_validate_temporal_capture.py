"""Validate a v9 quality capture before replay. Read-only, bounded sampling.

This checks data contracts, not perceptual correctness or NGX history equivalence.
Usage: python -B afw_validate_temporal_capture.py <Temporal-directory>
"""
import json
import math
from pathlib import Path
import struct
import sys

FORMATS = {10: 8, 28: 4, 29: 4, 34: 4, 41: 4, 42: 4, 61: 1, 62: 1}
INPUTS = [f'{view}_{kind}' for view in ('source', 'native_target', 'current_other_eye')
          for kind in ('color', 'depth', 'motion_vectors', 'camera_motion_vectors', 'first_person_mask')]
OUTPUTS = ['warped_output', 'warped_output_motion_vectors', 'warped_output_depth', 'stereo_ownership']
UPSCALE = ['color', 'motion', 'depth', 'bias', 'output']


def require(condition, message):
    if not condition:
        raise ValueError(message)


def header(path):
    with path.open('rb') as f:
        raw = f.read(36)
    require(len(raw) == 36, f'{path.name}: short header')
    magic, version, size, w, h, fmt, bpp, row = struct.unpack('<8s7I', raw)
    require(magic == b'AFWTEX1\0' and version == 1 and size == 36, f'{path.name}: bad header')
    require(w > 0 and h > 0 and fmt in FORMATS and bpp == FORMATS[fmt], f'{path.name}: format')
    require(row == w * bpp and path.stat().st_size == size + row * h, f'{path.name}: truncated payload')
    return w, h, fmt


def finite(values, count):
    return len(values) == count and all(isinstance(v, (int, float)) and math.isfinite(v) for v in values)


def validate(root):
    root = Path(root).resolve()
    sequence = json.loads((root / 'sequence_manifest.json').read_text())
    require(sequence['formatVersion'] == 9 and sequence['complete'], 'incomplete or wrong-version bundle')
    require(sequence['opaqueUpscalerInitialHistoryCaptured'] is False, 'unsupported opaque history claim')
    frames = sequence['frames']
    require(8 <= len(frames) <= 48 and len(frames) % 2 == 0, 'unexpected burst length')
    pre_frames = sequence.get('preMotionFrames', 8)  # initial v9 used a fixed pre-roll
    require(pre_frames in (4, 8) and len(frames) >= pre_frames + 4, 'invalid pre-motion length')
    require(sequence.get('plannedFrameCount', len(frames)) == len(frames), 'truncated burst')
    for name in ('warp_shader.hlsl', 'stereo_shader.hlsl'):
        require((root / name).stat().st_size > 0, f'missing {name}')
    previous = None
    dimensions = None
    flags = set()
    reset_count = 0
    upscaler_modes = set()
    for i, entry in enumerate(frames):
        folder = (root / entry['folder']).resolve()
        require(folder.parent == root, 'frame path escapes bundle')
        require(entry['valid'], f'frame {i} was rejected by recorder')
        m = json.loads((folder / 'manifest.json').read_text())
        if sequence.get('recorderRevision', 1) >= 3:
            require(m.get('playerMaskContract') == 'lighting-player-v1', f'frame {i}: unverified player-mask contract')
            require(type(m.get('upscalerExpected')) is bool, f'frame {i}: missing explicit upscaler mode')
        eye, gen = m['outputEye'], m['targetGeneration']
        require(m['formatVersion'] == 9 and eye in (0, 1), f'frame {i}: version/eye')
        require(gen == entry['generation'] and eye == entry['outputEye'], f'frame {i}: index mismatch')
        require(m['sourceEye'] == eye and m['currentOtherEye'] == 1-eye, f'frame {i}: source mapping')
        require(m['sourceGeneration'] + 1 == gen, f'frame {i}: history age')
        require(m['nativeTargetFreshlyRendered'], f'frame {i}: no native oracle')
        require(m['phase'] == ('pre' if i < pre_frames else 'motion'), f'frame {i}: phase')
        require(m['sourceDisplayTime'] < m['nativeTargetDisplayTime'], f'frame {i}: source timestamp')
        if previous:
            require(gen == previous['targetGeneration'] + 1 and eye != previous['outputEye'], f'frame {i}: cadence gap')
            require(m['nativeTargetDisplayTime'] > previous['nativeTargetDisplayTime'], f'frame {i}: timestamp order')
        for key in ('sourceHasFirstPersonMask', 'nativeTargetHasFirstPersonMask', 'currentOtherEyeHasFirstPersonMask'):
            require(m[key], f'frame {i}: exact first-person mask unavailable ({key})')
        for key in ('sourceJitterPixels', 'nativeTargetJitterPixels', 'currentOtherEyeJitterPixels'):
            require(finite(m[key], 2), f'frame {i}: nonfinite jitter')
        require(len(m['rendererCameras']) == 3, f'frame {i}: camera count')
        for c in m['rendererCameras']:
            require(c['validBits'] == 7 and c['geometryValidBits'] == 15, f'frame {i}: incomplete camera metadata')
            for key in ('currentVP', 'previousVP', 'cameraClipToClip', 'view'):
                require(finite(c[key], 16), f'frame {i}: invalid matrix {key}')
            for key in ('actorPosition', 'cameraPosition', 'originDelta'):
                require(finite(c[key], 3), f'frame {i}: invalid origin {key}')
        sizes = {name: header(folder / f'{name}.afwtex') for name in INPUTS + OUTPUTS}
        if dimensions is None:
            dimensions = sizes['native_target_color'][:2]
        require(sizes['native_target_color'][:2] == dimensions, f'frame {i}: resolution changed')
        for name in ('warp_constants', 'stereo_world_constants', 'stereo_body_constants'):
            raw = (folder / f'{name}.bin').read_bytes()
            require(len(raw) in (496, 512), f'frame {i}: bad constants size')
            constants = struct.unpack(f'<{len(raw) // 4}f', raw)
            require(finite(constants, len(constants)), f'frame {i}: bad constants')
            if name == 'warp_constants':
                require(constants[31] == 0, f'frame {i}: debug oracle may be used')
                if len(constants) == 128:
                    require(all(v in (0, 1) for v in constants[124:126]) and
                            constants[126:] == (0, 0), f'frame {i}: bad player-mask flags')
        ups = m['upscalerDispatches']
        expected_upscaler = m.get('upscalerExpected', True)  # older captures required DLSS
        upscaler_modes.add('dlss' if expected_upscaler else 'none')
        require(len(ups) == 2, f'frame {i}: missing upscaler records')
        for e, up in enumerate(ups):
            if not expected_upscaler:
                require(up['eye'] == e and not up['valid'] and not up['dispatchOK'] and up['presentBits'] == 0,
                        f'frame {i}: unexpected upscaler data in AFW-only capture')
                continue
            require(up['eye'] == e and up['valid'] and up['dispatchOK'], f'frame {i}: failed eye {e} evaluation')
            require(up['kind'] == 1 and up['handleIndex'] == e, f'frame {i}: wrong NGX history handle')
            require(up['generation'] == gen and bool(up['temporalAFW']) == (e == eye), f'frame {i}: wrong NGX cadence')
            require(up['presentBits'] & 23 == 23, f'frame {i}: missing NGX inputs')
            require(finite(up['jitterPixels'], 2) and finite(up['mvScale'], 2), f'frame {i}: invalid NGX phase')
            require(math.isfinite(up['deltaTimeMs']) and up['deltaTimeMs'] >= 1, f'frame {i}: invalid delta time')
            flags.add(up['featureFlags']); reset_count += bool(up['reset'])
            for t, name in enumerate(UPSCALE):
                if up['presentBits'] & (1 << t):
                    w, h, _ = header(folder / f'upscale_eye{e}_{name}.afwtex')
                    expected = up['outputSize'] if t == 4 else up['renderSize']
                    require([w, h] == expected, f'frame {i}: NGX {name} size mismatch')
        previous = m
    require(len(upscaler_modes) == 1, 'upscaler mode changed within burst')
    return dict(frames=len(frames), preMotionFrames=pre_frames, renderSize=dimensions,
                upscalerModes=sorted(upscaler_modes), dlssFeatureFlags=sorted(flags),
                dlssDepthInverted=sorted({bool(f & 8) for f in flags}), resets=reset_count,
                note='Structural checks only; lighting-player masks do not identify HUD. When enabled, warm NGX outputs are captured but initial opaque history is not replayable.')


if __name__ == '__main__':
    try:
        print(json.dumps(validate(sys.argv[1]), indent=2))
    except (ValueError, KeyError, OSError, IndexError, struct.error) as exc:
        print(f'INVALID CAPTURE: {exc}', file=sys.stderr)
        sys.exit(1)
