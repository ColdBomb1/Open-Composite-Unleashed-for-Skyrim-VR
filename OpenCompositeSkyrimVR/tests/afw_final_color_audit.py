"""Inspect actual final-color capture pixels; no synthesis or reconstruction."""
import argparse
import hashlib
import json
import math
import re
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from afw_material_oracle_audit import metadata, decode


def load_final(path):
    fields = metadata(path, allow_candidate=True)
    if fields.get('final_color_capture_version') not in ('1', '2'):
        raise ValueError('Unsupported final-color capture')
    arrays, raw, layouts, buffers = {}, {}, {}, {}
    total = 0
    for key, value in fields.items():
        if not key.endswith('_layout'):
            continue
        name = key[:-7]
        if not re.fullmatch(r'[a-z0-9-]+', name):
            raise ValueError('Invalid plane name')
        w, h, fmt, bpp = map(int, value.split(','))
        if not (0 < w <= 65536 and 0 < h <= 16384 and bpp in (1, 2, 4, 8)):
            raise ValueError('Invalid plane dimensions')
        total += w*h*bpp
        if total > 128*1024**2 or len(raw) >= 512:
            raise ValueError('Capture budget exceeded')
        file = path.with_name(path.stem+'-'+name+'.bin')
        if file.stat().st_size != w*h*bpp:
            raise ValueError('Plane byte count mismatch: '+name)
        data = file.read_bytes()
        raw[name], layouts[name] = data, (w, h, fmt, bpp)
        if fmt == 0:
            if h != 1 or bpp != 1:
                raise ValueError('Invalid buffer plane')
            buffers[name] = {'bytes': w, 'sha256': hashlib.sha256(data).hexdigest(),
                             'bound_range': fields.get(name+'_range')}
        else:
            arrays[name] = decode(data, w, h, fmt)
    if total != int(fields['payload_bytes']) or len(raw) != int(fields['planes']):
        raise ValueError('Bundle totals mismatch')
    for eye in (0, 1):
        for suffix in ('post-deferred', 'original-write-coverage', 'submitted'):
            if f'eye{eye}-{suffix}' not in arrays:
                raise ValueError('Required final-color plane absent')
    return fields, arrays, raw, layouts, buffers


def copy_metrics(arrays, raw, prefix, suffix, coverage=None):
    before, after = (f'{prefix}-destination-{stage}-{suffix}' for stage in ('before', 'after'))
    if before not in arrays or after not in arrays:
        raise ValueError('Incomplete before/after pair')
    a, b = arrays[before][..., :3], arrays[after][..., :3]
    if a.shape != b.shape:
        raise ValueError('Before/after grid mismatch')
    changed = np.any(a != b, axis=2)
    result = {'output_changed_pixels': int(changed.sum()), 'sources': []}
    if coverage is not None and coverage.shape == changed.shape:
        result['output_changed_coverage_pixels'] = int((changed & coverage).sum())
    submit = suffix+'-submitted'
    if submit in raw:
        result['after_equals_submit_bytes'] = raw[after] == raw[submit]
    # v1 used one t0 source; v2 records independent t0/t1 inputs.
    sources = [f'{prefix}-source-before-{suffix}'] + [
        f'{prefix}-source-t{i}-before-{suffix}' for i in (0, 1)]
    for name in sources:
        if name not in arrays:
            continue
        src = arrays[name]
        item = {'plane': name, 'source_equals_destination_before_bytes': raw[name] == raw[before]}
        if src.shape[-1] == 4:
            item.update(source_alpha_min=float(src[..., 3].min()),
                        source_alpha_max=float(src[..., 3].max()),
                        uniform_black_alpha_one=bool(np.all(src[..., :3] == 0) and np.all(src[..., 3] == 1)))
        result['sources'].append(item)
    return result

def scene_transfer_metrics(fields, arrays, raw, layouts, eye):
    """Same-eye copy-to-HDR interval, not a claim about an unknown producer."""
    scopes = sorted((int(re.search(r'\d+$', k[:-6]).group()), k[:-6], v)
                    for k, v in fields.items()
                    if re.fullmatch(r'final-(draw|dispatch)\d+_scope', k))
    copy = None
    results = []
    for _, prefix, scope in scopes:
        if scope in ('ISCopySubRegionCS', 'ISCopySubRegionCS/Dispatch'):
            copy = prefix
        if scope not in ('ISHDRTonemapBlendCinematic', 'ISHDRTonemapBlendCinematicFade') or not copy:
            continue
        before = f'{copy}-destination-after-eye{eye}'
        after = f'{prefix}-source-t1-before-eye{eye}'
        if before not in arrays or after not in arrays:
            continue
        record = {'from_plane': before, 'to_plane': after,
                  'interpretation': 'same_eye_interval_not_identified_producer'}
        sources = [fields.get(n + '_source', '').split(',') for n in (before, after)]
        rects = [fields.get(n + '_rect') for n in (before, after)]
        if (layouts[before] != layouts[after] or arrays[before].shape != arrays[after].shape or
                len(sources[0]) != 3 or len(sources[1]) != 3 or sources[0][:2] != sources[1][:2] or
                not rects[0] or rects[0] != rects[1]):
            record['omission'] = 'unverified_matching_grid_format_or_crop'
            results.append(record)
            continue
        a, b = (arrays[n][..., :3] for n in (before, after))
        if a.shape[-1] != 3 or not (np.isfinite(a).all() and np.isfinite(b).all()):
            record['omission'] = 'non_rgb_or_nonfinite_pixels'
            results.append(record)
            continue
        changed = np.any(a != b, axis=2)
        record.update(from_resource=sources[0][2], to_resource=sources[1][2],
                      equal_bytes=raw[before] == raw[after], changed_pixels=int(changed.sum()),
                      max_rgb_abs_difference=float(np.max(np.abs(b - a))),
                      mean_rgb_before=a.mean(axis=(0, 1)).tolist(), mean_rgb_after=b.mean(axis=(0, 1)).tolist())
        ratios = []
        for channel in range(3):
            valid = a[..., channel] > 1e-8
            ratios.append(float(np.median(b[..., channel][valid] / a[..., channel][valid])) if valid.any() else None)
        record['median_rgb_ratio_nonzero_source'] = ratios
        mask_name = f'eye{eye}-original-write-coverage'
        if (mask_name in arrays and arrays[mask_name].shape[:2] == changed.shape and
                fields.get(mask_name + '_rect') == rects[0]):
            mask = arrays[mask_name][..., 0] > 0
            record['coverage_pixels'] = int(mask.sum())
            record['changed_coverage_pixels'] = int((changed & mask).sum())
        results.append(record)
    return results


def audit(capture, output):
    output.mkdir(parents=True, exist_ok=True)
    results=[]
    for path in sorted(capture.glob('sample-*.txt')):
        if not re.fullmatch(r'sample-\d+', path.stem): continue
        fields,arrays,raw,layouts,buffers=load_final(path)
        result={'sample':path.stem,'sequence':fields['sequence'],'real_eye':int(fields['source_eye']),
                'buffers':buffers,'eyes':[],'unknown_eye_mono_copies':[]}
        prefixes=sorted({name.split('-destination-before-')[0] for name in arrays if '-destination-before-' in name},
                        key=lambda p:int(re.search(r'\d+$',p).group()))
        for prefix in prefixes:
            if prefix+'-destination-before-mono' in arrays:
                result['unknown_eye_mono_copies'].append(dict(pass_id=prefix, **copy_metrics(arrays,raw,prefix,'mono')))
        for eye in (0,1):
            coverage=arrays[f'eye{eye}-original-write-coverage'][...,0]>0
            er={'eye':eye,'coverage_pixels':int(coverage.sum()),'copies':[],
                'scene_copy_to_hdr':scene_transfer_metrics(fields,arrays,raw,layouts,eye)}
            names=[n for n in (f'eye{eye}-post-sss-1',f'eye{eye}-post-deferred',f'eye{eye}-original-write-coverage') if n in arrays]
            for prefix in prefixes:
                suffix=f'eye{eye}';before=f'{prefix}-destination-before-{suffix}';after=f'{prefix}-destination-after-{suffix}'
                if before not in arrays:continue
                record=copy_metrics(arrays,raw,prefix,suffix,coverage)
                record.update(pass_id=prefix,scope=fields[prefix+'_scope'],phase=fields.get(prefix+'_phase'),
                              blend_rt0=fields.get(prefix+'_blend_rt0'))
                er['copies'].append(record);names += [s['plane'] for s in record['sources']]+[before,after]
            names.append(f'eye{eye}-submitted')
            card=Image.new('RGB',(512*4,540*math.ceil(len(names)/4)),(25,25,25));draw=ImageDraw.Draw(card)
            for i,name in enumerate(names):
                a=arrays[name];rgb=a[...,:3]
                if rgb.shape[-1]==1:rgb=np.repeat(rgb/255,3,axis=2)
                # Linear HDR intermediates are gamma-previewed only for display.
                # Original bytes remain untouched and quantitative tests above do not use this preview.
                if layouts[name][2] in (26,10):rgb=np.maximum(rgb,0)**(1/2.2)
                rgb=np.uint8(np.rint(np.clip(np.nan_to_num(rgb),0,1)*255))
                pic=Image.fromarray(rgb);pic.save(output/f'{path.stem}-eye{eye}-{name}.png')
                card.paste(pic,((i%4)*512,(i//4)*540+28));draw.text(((i%4)*512+5,(i//4)*540+7),name,fill='white')
            card.save(output/f'{path.stem}-eye{eye}-stages.png');result['eyes'].append(er)
        results.append(result)
    if not results:raise ValueError('No completed final-color samples')
    (output/'audit.json').write_text(json.dumps(results,indent=2)+'\n')
    print(json.dumps(results,indent=2))

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('capture',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();audit(a.capture,a.output)
