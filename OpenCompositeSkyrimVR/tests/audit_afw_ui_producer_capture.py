"""Audit original UI producer inputs; this does not certify a mono UI renderer."""
import argparse
import json
from pathlib import Path
import numpy as np


def audit_sample(root, index):
    meta = {}
    for line in (root/f'sample-{index}.txt').read_text().splitlines():
        key, sep, value = line.partition('=')
        if sep:
            if key.endswith('_layout'):
                assert key not in meta, f'duplicate plane: {key}'
            meta[key] = value
    for key, value in dict(ui_producer_version='98', original_draws_only='1', render_policy_changed='0',
                           ui_source_exact_identity='1', bundle_complete='1', submit_observed='0', shader_rewritten='0').items():
        assert meta[key] == value, key
    planes = {}
    for key, value in meta.items():
        if key.endswith('_layout'):
            name = key[:-7]
            w, h, fmt, bpp = map(int, value.split(','))
            path = root/f'sample-{index}-{name}.bin'
            assert path.stat().st_size == w*h*bpp, name
            planes[name] = (path, w, h, fmt, bpp)
    draws = int(meta['ui_producer_draws'])
    for d in range(1, draws+1):
        prefix = f'final-draw{d}'
        for stage in ('vs', 'ps'):
            path = planes[f'{prefix}-{stage}-bytecode'][0]
            assert path.read_bytes()[:4] == b'DXBC', path
        assert meta[f'{prefix}_scope'] == 'UI-producer-original'
        if int(meta[f'{prefix}_input_layout_identity']):
            assert planes[f'{prefix}-layout-elements'][1] % 88 == 0
    def image(name):
        path, w, h, fmt, bpp = planes[name]
        assert fmt == 28 and bpp == 4
        return np.memmap(path, mode='r', dtype='u1', shape=(h, w, 4))
    before, ui, after = [image(n) for n in ('world-before-ui-full', 'assembled-ui-full', 'world-after-ui-full')]
    assert before.shape == ui.shape == after.shape
    peak, bad = 0., 0
    for y in range(0, before.shape[0], 128):
        u = np.asarray(ui[y:y+128], dtype=np.float32)
        expected = np.minimum(255, u[:, :, :3] + before[y:y+128, :, :3] * u[:, :, 3:4]/255)
        delta = np.abs(expected-after[y:y+128, :, :3])
        peak = max(peak, float(delta.max()))
        bad += int(np.any(delta > 1.1, axis=2).sum())
    assert bad == 0, f'final blend mismatch: {bad}'
    omissions = {k: v for k, v in meta.items() if k.endswith(('_omitted', '_omission')) and v != '0'}
    return dict(sequence=int(meta['sequence']), draws=draws, planes=len(planes), blendMaxError=peak,
                omissions=omissions, recordedInputsHaveOmissions=bool(omissions), monoUIValidated=False)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('capture', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--samples', type=int, default=2)
    a = p.parse_args()
    report = dict(schema=98, samples=[audit_sample(a.capture, i+1) for i in range(a.samples)], performanceRepresentative=False)
    a.output.write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report))
