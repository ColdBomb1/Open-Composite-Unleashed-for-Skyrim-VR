"""Audit original per-eye UI-boundary observations; never certify unseen UI."""
import argparse
import json
import re
from pathlib import Path

import numpy as np
from PIL import Image
from afw_material_oracle_audit import decode


def load(path):
    fields = {}
    for line in path.read_text().splitlines():
        if '=' not in line:
            continue
        key, value = line.split('=', 1)
        if key in fields:
            raise ValueError('Duplicate metadata: ' + key)
        fields[key] = value
    for key, expected in {'menu_boundary_capture_version': '1', 'bundle_complete': '1',
                          'production_input': '0', 'render_policy_changed': '0',
                          'submit_eye_bits': '3'}.items():
        if fields.get(key) != expected:
            raise ValueError('Invalid contract: ' + key)
    arrays, raw, layouts = {}, {}, {}
    total = 0
    for key, value in fields.items():
        if not key.endswith('_layout'):
            continue
        name = key[:-7]
        if not re.fullmatch('[a-z0-9-]+', name):
            raise ValueError('Invalid plane name')
        w, h, fmt, bpp = map(int, value.split(','))
        if not (0 < w <= 65536 and 0 < h <= 16384 and bpp in (1, 2, 4, 8)):
            raise ValueError('Invalid plane dimensions')
        total += w*h*bpp
        if total > 128*1024**2 or len(raw) >= 512:
            raise ValueError('Payload budget')
        file = path.with_name(path.stem+'-'+name+'.bin')
        if file.stat().st_size != w*h*bpp:
            raise ValueError('Plane byte count')
        raw[name] = file.read_bytes()
        layouts[name] = (w, h, fmt, bpp)
        if fmt:
            arrays[name] = decode(raw[name], w, h, fmt)
    if total != int(fields['payload_bytes']) or len(raw) != int(fields['planes']):
        raise ValueError('Bundle totals')
    if any(f'eye{eye}-submitted' not in arrays for eye in (0, 1)):
        raise ValueError('Missing eye')
    return fields, arrays, raw, layouts


def audit(path, output):
    fields, arrays, raw, layouts = load(path)
    output.mkdir(parents=True, exist_ok=True)
    result = {'sequence': int(fields['sequence']), 'render_skip': int(fields['render_skip']),
              'ui_coverage_certified': False, 'pre_ui_world_certified': False,
              'capture_is_performance_measurement': False, 'events': []}
    result['warped_output_captured'] = fields.get('warp_output_eye_bits') == '3'
    result['ui_output_checks'] = []
    for key, scope in fields.items():
        if not re.fullmatch(r'final-(draw|dispatch)\d+_scope', key):
            continue
        prefix = key[:-6]
        event = {'event': prefix, 'scope': scope, 'eyes': []}
        for eye in (0, 1):
            stem = f'{prefix}-destination-'
            before, after = (f'{stem}{phase}-eye{eye}' for phase in ('before', 'after'))
            source = f'{prefix}-source-t0-before-eye{eye}'
            if before not in arrays or after not in arrays:
                continue
            a, b = arrays[before], arrays[after]
            record = {'eye': eye, 'changed_pixels': int(np.any(a[..., :3] != b[..., :3], axis=-1).sum()),
                      'after_equals_submit_bytes': raw[after] == raw[f'eye{eye}-submitted']}
            submit = f'eye{eye}-submitted'
            record['destination_matches_submit_resource'] = (
                fields.get(after+'_source', '').split(',')[-1] == fields.get(submit+'_source', '').split(',')[-1])
            if source in arrays:
                s = arrays[source]
                record['source_neutral_pixels'] = int((np.all(s[..., :3] == 0, axis=-1) & (s[..., 3] == 1)).sum()) if s.shape[-1] == 4 else None
                # This residual tests a hypothesis only. Bound geometry, view
                # formats, sampler, coordinate transforms and later writes still
                # require inspection; a matching crop cannot certify all menus.
                blend = fields.get(prefix+'_blend_rt0', '').split(',')
                view = fields.get(prefix+'_rt0_view', '').split(',')[0]
                src_view = fields.get(prefix+'_t0_view', '').split(',')[0]
                if (blend[:4] == ['1', '2', '5', '1'] and s.shape == a.shape == b.shape
                        and s.shape[-1] == 4 and view == '28' and src_view == '28'):
                    prediction = np.clip(s[..., :3] + a[..., :3]*s[..., 3:4], 0, 1)
                    record['same_coordinate_transmittance_hypothesis_max_error'] = float(np.max(np.abs(prediction-b[..., :3])))
                    warp = arrays.get(f'eye{eye}-warped-with-ui')
                    if scope == 'ISCopyDynamicFetchDisabled' and warp is not None and warp.shape == s.shape:
                        # Independent of reconstructed world color: opaque UI
                        # constrains the result to U.rgb .. U.rgb+U.a, plus rounding.
                        opaque = s[..., 3] <= 1/255
                        lo = s[..., :3]-1/255
                        hi = np.minimum(1, s[..., :3]+s[..., 3:4])+1/255
                        bad = np.any((warp[..., :3]<lo) | (warp[..., :3]>hi), axis=-1)
                        result['ui_output_checks'].append({
                            'event': prefix, 'eye': eye,
                            'source_ui_pixels': int((np.any(s[..., :3]!=0, axis=-1) | (s[..., 3]!=1)).sum()),
                            'source_opaque_ui_pixels': int(opaque.sum()),
                            'warped_opaque_ui_outside_possible_blend': int((bad & opaque).sum()),
                            'is_native_reference': False})
                else:
                    record['blend_residual_omitted'] = 'requires_RGBA8_UNORM_views_and_ONE_SRC_ALPHA_ADD_same_grid'
            event['eyes'].append(record)
        if event['eyes']:
            result['events'].append(event)
    for name in ['eye0-submitted', 'eye1-submitted', 'final-ui-source-full',
                 'eye0-warped-with-ui', 'eye1-warped-with-ui']:
        if name in arrays:
            rgb = np.nan_to_num(arrays[name][..., :3], nan=0, posinf=1, neginf=0)
            Image.fromarray(np.uint8(np.clip(rgb, 0, 1)*255)).save(output/(path.stem+'-'+name+'.png'))
    (output/(path.stem+'-audit.json')).write_text(json.dumps(result, indent=2)+'\n')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    files = sorted(p for p in args.capture.glob('sample-*.txt') if re.fullmatch(r'sample-\d+', p.stem))
    if not files:
        raise SystemExit('No completed menu samples')
    print(json.dumps([audit(p, args.output) for p in files], indent=2))
