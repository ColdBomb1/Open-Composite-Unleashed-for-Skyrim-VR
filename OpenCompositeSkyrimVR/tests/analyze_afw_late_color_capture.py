"""Validate V87 paired captures without inferring whole-frame safety or speed."""
from pathlib import Path
import argparse
import hashlib
import json
import math
import struct

SHADERS = {
    'tone-vs': '390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30',
    'vr-vs': '390c8ee47eff642e092f99e40146e6bdbe77f9de500454dd61cc08826905aa30',
    'tone-ps': '37f49bbf1f093baa0f5df673133e3144635764bef9bbda44643893350d7ab89d',
    'vr-ps': 'eeb552f8b0e74aabab5512044f4cee061504a4b27fe9b32b992b316f73d0099a',
}


def metadata(path):
    rows = {}
    for line in path.read_text().splitlines():
        if '=' not in line:
            raise ValueError('invalid metadata')
        key, value = line.split('=', 1)
        if key in rows:
            raise ValueError('duplicate metadata key: ' + key)
        rows[key] = value
    return rows


def analyze(directory):
    status = metadata(directory / 'status.txt')
    if status.get('complete') != '1' or status.get('saved') != '2' or 'failed' in status:
        raise ValueError('capture incomplete or failed')
    result = {'version': 87, 'captureOnly': True, 'wholeFrameSafetyProven': False,
              'performanceMeasured': False, 'frames': []}
    for eye in range(2):
        prefix = 'eye-' + str(eye)
        rows = metadata(directory / (prefix + '.txt'))
        for key, expected in {'version': '87', 'eye': str(eye), 'bundle_complete': '1',
                              'original_draws_unchanged': '1'}.items():
            if rows.get(key) != expected:
                raise ValueError('bad ' + key)
        payload, blobs, layouts, records = 0, {}, {}, []
        for key, value in rows.items():
            if not key.endswith('_layout'):
                continue
            name = key[:-7]
            if '/' in name or '\\' in name or '..' in name:
                raise ValueError('invalid plane name')
            w, h, fmt, bpp = map(int, value.split(','))
            if not (0 < w <= 65536 and 0 < h <= 16384 and bpp in (1, 2, 4, 8, 16)):
                raise ValueError('invalid plane layout')
            blob = (directory / (prefix + '-' + name + '.bin')).read_bytes()
            if len(blob) != w * h * bpp:
                raise ValueError('wrong plane size: ' + name)
            payload += len(blob)
            if payload > 512 * 1024 * 1024:
                raise ValueError('payload budget exceeded')
            blobs[name], layouts[name] = blob, (w, h, fmt, bpp)
            digest = hashlib.sha256(blob).hexdigest()
            records.append({'plane': name, 'bytes': len(blob), 'sha256': digest})
            if name in SHADERS and digest != SHADERS[name]:
                raise ValueError('unexpected shader: ' + name)
        if payload != int(rows['payload_bytes']):
            raise ValueError('payload total mismatch')
        for name in SHADERS:
            if name not in blobs:
                raise ValueError('missing shader')
        w, h, fmt, bpp = layouts['tone-output']
        if w % 2 or (fmt, bpp) != (28, 4) or layouts['vr-output'] != layouts['tone-output']:
            raise ValueError('unsupported final color domain')
        if layouts['coverage'] != (w, h, 62, 1):
            raise ValueError('unsupported coverage domain')
        for stage in ('tone', 'vr'):
            if layouts[stage + '-depth'][:2] != (w, h):
                raise ValueError('depth domain mismatch')
            viewport = struct.unpack('<6f', blobs[stage + '-viewport'])
            if viewport != (0, 0, w, h, 0, 1):
                raise ValueError('unsupported viewport')
        first, count = map(int, rows['vr-ps-b2_range'].split(','))
        if first < 0 or count < 4 or (first + 4) * 16 > len(blobs['vr-ps-b2']):
            raise ValueError('VR constants range')
        scale = struct.unpack_from('<4f', blobs['vr-ps-b2'], first * 16 + 48)
        if not all(math.isfinite(v) for v in scale):
            raise ValueError('nonfinite scale')
        expected = (1, 1, (w-1)/w, (h-1)/h)
        # Observation only: even a match does not authorize earlier omission.
        mapping = all(abs(a-b) <= 2e-7 for a, b in zip(scale, expected))
        mask = blobs['coverage']
        if any(x not in (0, 255) for x in mask):
            raise ValueError('unexpected coverage values')
        partner = 1 - eye
        covered = sum(mask[y*w + partner*w//2:y*w + (partner+1)*w//2].count(255) for y in range(h))
        result['frames'].append({'eye': eye, 'sequence': int(rows['sequence']),
                                'width': w, 'height': h, 'upsampleParams': scale,
                                'matchesObservedEngineUnitMapping': mapping,
                                'partnerCoverageFraction': covered/(w*h/2),
                                'payloadBytes': payload, 'planes': records})
    if result['frames'][0]['sequence'] == result['frames'][1]['sequence']:
        raise ValueError('both eyes have same sequence')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    print(json.dumps(analyze(args.directory), indent=2))
