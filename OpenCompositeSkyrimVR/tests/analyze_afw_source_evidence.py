"""Validate raw upstream captures and compare water history/stability by mode.

Different live windows are not same-state reference pairs. Co-located alpha
coverage is a diagnostic, not the shader's motion-reprojected acceptance rate.
"""
import argparse
import hashlib
import json
from collections import defaultdict
from pathlib import Path

import numpy as np


def unpack_hdr(bits):
    """DXGI_R11G11B10_FLOAT: unsigned5-bit exponent, 6/6/5 mantissas."""
    channels = []
    for shift, mantissa_bits in ((0, 6), (11, 6), (22, 5)):
        component = bits >> shift
        exponent = (component >> mantissa_bits) & 31
        mantissa = component & ((1 << mantissa_bits)-1)
        value = np.ldexp(mantissa.astype(np.float32)/(1 << mantissa_bits)+(exponent != 0),
                         np.where(exponent != 0, exponent.astype(np.int32)-15, -14))
        value = np.where(exponent == 31, np.where(mantissa == 0, np.inf, np.nan), value)
        channels.append(value)
    return np.stack(channels, axis=-1)


def finite_mean(values):
    values = values[np.isfinite(values)]
    return float(values.mean()) if values.size else None


def read_plane(folder, info):
    path = folder/info['file']
    if path.parent != folder or path.name != info['file']:
        raise ValueError('Nonlocal capture filename')
    raw = path.read_bytes()
    assert len(raw) == info['bytes'] == info['width']*info['height']*info['bytesPerPixel']
    assert hashlib.sha256(raw).hexdigest() == info['sha256']
    fmt = info['format']
    if fmt == 26:
        return unpack_hdr(np.frombuffer(raw, dtype='<u4').reshape(info['height'], info['width']))
    if fmt == 2: dtype, channels, scale = '<f4', 4, 1
    elif fmt == 10: dtype, channels, scale = '<f2', 4, 1
    elif fmt == 34: dtype, channels, scale = '<f2', 2, 1
    elif fmt in (28, 29): dtype, channels, scale = 'u1', 4, 255
    elif fmt == 41: dtype, channels, scale = '<f4', 1, 1
    elif fmt == 44: dtype, channels, scale = '<u4', 1, 1
    else: raise ValueError(f'Unsupported format {fmt}')
    image = np.frombuffer(raw, dtype=dtype).reshape(info['height'], info['width'], channels)
    if fmt == 44:
        return (image & 0xffffff).astype(np.float32)/0xffffff
    return image.astype(np.float32)/scale


def analyze(root):
    root = Path(root)
    frames = []
    previous = {}
    counts = defaultdict(int)
    layouts=set()
    material_frames=[]
    for path in sorted(root.glob('*/capture.json'), key=lambda p: int(p.parent.name.split('-')[1])):
        record = json.loads(path.read_text())
        assert record['complete'] and record['schema'] == 1 and record['sourceWrites'] == 0
        assert record['performanceBenchmark'] is False and record['gpuWaits'] is False
        phase, eye, frame = record['phase'], record['eye'], record['frame']
        layout=record.get('layout','central_vertical');layouts.add(layout)
        phases=(0,1,2,5) if layout=='offcenter_water' else (0,1,5)
        assert phase in phases and eye in (0, 1) and record['reduced'] == (phase in (1,2))
        override = record.get('historyOverride')
        if override:
            assert phase in (1,2) and record['historyInputTarget'] is None
            assert override['policy'] == 'same_physical_eye_native_water'
            assert override['age'] == 2 and override['sourceFrame'] == frame-2
        assert {record.get('nativeHistoryInputTarget', record['historyInputTarget']), record['historyOutputTarget']} == {89, 90}
        planes = {i['name']: read_plane(path.parent, i) for i in record['files']}
        assert len(planes) == len(record['files'])
        rows = []
        regions=range(record.get('regionCount',3))
        if record.get('layout')=='offcenter_water':
            assert record['regionCount']==1 and record['depthCaptured'] and record['surfaceDepthCaptured']
            assert len(planes)==(16 if record.get('materialEvidence') else 9)
            if record.get('materialEvidence'):
                assert record['materialDraws'] and record['materialNativeDrawsAdded']==0
                material_frames.append((phase,eye,frame))
                labels={f['name'] for f in record['files'] if f['name'].startswith('material-')}
                assert len(labels)==7
                ids=planes['material-primitive-draw-depth-skylight-0']
                covered=ids[...,1]>0
                assert covered.any() and np.isfinite(ids[covered]).all()
                assert np.all(ids[...,1][covered]<=len(record['materialDraws']))
            assert len(record['samplers'])==5
        for region in regions:
            get = lambda name: planes[f'{name}-{region}']
            mask, history, current, blended, final = [get(n) for n in ('water-mask', 'history-input', 'water-current', 'water-blended', 'final')]
            wet = mask[..., 2] >= 1e-4
            finite = np.isfinite(history).all(axis=-1)
            valid = finite & (history[..., 3] > 0)
            output = get('history-output')
            row = dict(region=region, pixels=int(wet.size), wetPixels=int(wet.sum()),
                colocatedHistoryValidWetPixels=int((wet & valid).sum()),
                historyAlphaMeanOnWet=float(history[..., 3][wet & finite].mean()) if (wet & finite).any() else None,
                outputHistoryValidWetPixels=int((wet & (output[..., 3] > 0)).sum()),
                nonfiniteCurrentWetPixels=int((wet & ~np.isfinite(current).all(axis=-1)).sum()),
                nonfiniteBlendedWetPixels=int((wet & ~np.isfinite(blended).all(axis=-1)).sum()),
                blendChangeMeanOnWet=finite_mean(np.abs(blended[..., :3]-current[..., :3])[wet]))
            key = phase, eye, region
            if key in previous:
                old_frame, old_wet, old_final, old_current, old_blended = previous[key]
                common = wet & old_wet
                row.update(previousSameEyeFrame=old_frame, frameGap=frame-old_frame,
                    temporalFinalMeanOnWet=finite_mean(np.abs(final[..., :3]-old_final[..., :3])[common]),
                    temporalCurrentMeanOnWet=finite_mean(np.abs(current[..., :3]-old_current[..., :3])[common]),
                    temporalBlendedMeanOnWet=finite_mean(np.abs(blended[..., :3]-old_blended[..., :3])[common]))
            previous[key] = frame, wet, final, current, blended
            rows.append(row)
        counts[phase, eye] += 1
        frames.append(dict(frame=frame, eye=eye, phase=phase, historyInputTarget=record['historyInputTarget'],
            historyOutputTarget=record['historyOutputTarget'], waterDrawReduced=record['waterDrawReduced'],
            historyOverride=override, regions=rows))
    assert len(layouts)==1
    if material_frames:
        assert len(material_frames)==8 and {(p,e) for p,e,f in material_frames}=={(p,e) for p in phases for e in (0,1)}
    assert len(frames) == 8*len(phases) and all(counts[p, e] == 4 for p in phases for e in (0, 1)), counts
    for phase in phases:
        numbers = sorted(f['frame'] for f in frames if f['phase'] == phase)
        assert numbers == list(range(numbers[0], numbers[0]+8)), 'Missing consecutive frame'
    summary = []
    for phase in phases:
        for eye in (0, 1):
            rows = [r for f in frames if f['phase'] == phase and f['eye'] == eye for r in f['regions']]
            wet = sum(r['wetPixels'] for r in rows)
            summary.append(dict(phase=phase, eye=eye, wetPixels=wet,
                colocatedHistoryValidFraction=sum(r['colocatedHistoryValidWetPixels'] for r in rows)/wet if wet else None,
                outputHistoryValidFraction=sum(r['outputHistoryValidWetPixels'] for r in rows)/wet if wet else None))
    result = dict(passed=True, frames=frames, summary=summary, materialFrames=material_frames, performanceBenchmark=False,
        limits=['Co-located history coverage is not motion-reprojected shader acceptance.',
                'Native/reduced windows are different live times, not same-state reference images.',
                'Temporal differences include camera/animation motion; do not interpret as isolated noise.',
                'Only the recorded image regions are measured.'])
    (root/'analysis.json').write_text(json.dumps(result, indent=2)+'\n')
    return result


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('folder', type=Path)
    args = p.parse_args()
    result = analyze(args.folder)
    print(json.dumps(dict(passed=result['passed'], frames=len(result['frames']), summary=result['summary']), indent=2))
