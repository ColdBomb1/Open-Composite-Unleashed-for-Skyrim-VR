"""Prepare the observed V98 Journal quad for offline stereo/mono replay.

Shader hashes delimit the branch audit: this is not a general UI classifier.
Native world/depth/assembled UI are intentionally excluded from GPU inputs.
"""
import argparse
import hashlib
import json
import shutil
import struct
from pathlib import Path

SHADERS = {
    'vs': 'd73502ad118c3187fc70c603be4047566c30113dff71ee3d711a5d43a2db657d',
    'ps': 'a8d064f5f45aee1f8366327329cb62b72472279e67d3385115869806b773f309',
}


def prepare(capture, output):
    output.mkdir(parents=True, exist_ok=False)
    rows = []
    for index in (1, 2):
        stem = f'sample-{index}'
        meta = dict(line.split('=', 1) for line in (capture/f'{stem}.txt').read_text().splitlines() if '=' in line)
        assert meta['bundle_complete'] == '1' and meta['ui_producer_draws'] == '1'
        assert meta['final-draw1_kind'] == 'DrawIndexedInstanced'
        assert meta['final-draw1_args'] == '6,2,0,0,0'
        assert meta['final-draw1_topology'] == '4'
        assert meta['final-draw1_predicate'] == '0,0'
        read = lambda name: (capture/f'{stem}-final-draw1-{name}.bin').read_bytes()
        for stage, expected in SHADERS.items():
            assert hashlib.sha256(read(f'{stage}-bytecode')).hexdigest() == expected, 'shader branch audit is version-specific'
        # In this exact PS, t4/s4 are behind these two permutation bits;
        # t76/t77 are entirely inside if (cb6[57].x). They cannot execute.
        permutation = struct.unpack_from('<4I', read('ps-b4'))
        assert permutation[1] & (0x100000 | 0x80000) == 0
        assert struct.unpack_from('<I', read('ps-b6'), 57*16)[0] == 0
        # A missing PS b7 means unbound/zero, so the AFW discard is disabled.
        if f'final-draw1-ps-b7_layout' in meta:
            assert read('ps-b7') == bytes(16)
        control = struct.unpack('<4I', read('vs-b7'))
        assert not (control[0] == 0x41465736 and control[1] == control[3] == 1 and control[2] < 2)
        assert meta['final-draw1-raw-t0_view'] == '28,4,0,1'
        assert meta['final-draw1-vb0_binding'] == '24,0'
        assert meta['final-draw1_index_binding'] == '57,0'
        assert read('layout-elements') == b''.join(struct.pack('<64s6I', *el) for el in (
            (b'POSITION', 0, 2, 0, 0, 0, 0), (b'TEXCOORD', 0, 34, 0, 16, 0, 0)))
        # All used CB ranges are whole buffers, not sliced ring allocations.
        names = ['vs-bytecode', 'ps-bytecode', 'layout-elements', 'vb0', 'ib', 'raw-t0']
        for stage, slots in [('vs', [0, 1, 2, 7, 12, 13]), ('ps', [1, 2, 4, 5, 6, 13])]:
            for slot in slots:
                name = f'{stage}-b{slot}'
                assert meta[f'final-draw1-{name}_range'] == '0,4096'
                names.append(name)
        dest = output/'gpu-inputs'/stem
        dest.mkdir(parents=True)
        hashes = {}
        for name in names:
            data = read(name)
            (dest/f'{name}.bin').write_bytes(data)
            hashes[name] = hashlib.sha256(data).hexdigest()
        (dest/'metadata.txt').write_text((capture/f'{stem}.txt').read_text())
        (dest/'audited-journal-v98.txt').write_text('inactive=t4,s4,t76,t77\n')
        ref = output/'cpu-reference'/stem
        ref.mkdir(parents=True)
        for name in ['assembled-ui-full', 'world-before-ui-full', 'world-after-ui-full']:
            # CPU scoring only. Never copied into gpu-inputs.
            shutil.copyfile(capture/f'{stem}-{name}.bin', ref/f'{name}.bin')
        rows.append(dict(sample=index, sequence=int(meta['sequence']), inputHashes=hashes,
                         missingResourcesProvenInactive=[4, 76, 77],
                         depthPolicy='synthetic far plane; compare against native UI, no native scene depth'))
    result = dict(schema=98, source=str(capture.resolve()), samples=rows, runtimeEligible=False,
                  performanceRepresentative=False, scope='two observed Journal quads only')
    (output/'manifest.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('capture', type=Path)
    p.add_argument('output', type=Path)
    a = p.parse_args()
    prepare(a.capture, a.output)
