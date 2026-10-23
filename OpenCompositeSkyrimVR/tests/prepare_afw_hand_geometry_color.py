"""Prepare only current-real and previous-real textures for animated geometry replay.

Native target images stay in the independent source capture, for CPU scoring.
The target camera is shared engine state, not a rendered target image.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import numpy as np
from prepare_afw_source_canvas_replay import projection_infinity


def prepare(geometry, audit, output):
    records = json.loads((audit/'audit.json').read_text())
    partial=records.get('selection')=='completed-prefix'
    assert records['complete'] and len(records['frames']) == (4 if partial else 8)
    output.mkdir(parents=True, exist_ok=False)
    rows = []
    for sample in range(4,len(records['frames'])+1,4):
        record = records['frames'][sample-1]
        sources = [Path(p) for p in record['sourceFrames']]
        pair = [json.loads(p.read_text()) for p in sources]
        assert [m['eye'] for m in pair] == [0, 1]
        for eye in (0, 1):
            target, current = pair[eye], pair[1-eye]
            folder = sources[eye].parent.parent
            history_path = folder/f'frame-{4+eye}/metadata.json'
            history = json.loads(history_path.read_text())
            assert current['controlSequence'] == target['controlSequence'] == record['sequence']
            assert history['controlSequence']+1 == target['controlSequence']
            assert history['frame']+1 == target['frame'] == current['frame']
            assert history['eye'] == eye and current['eye'] == 1-eye
            assert len({m['resourceGeneration'] for m in (current, history, target)}) == 1
            assert all(m['semanticHandMaskAvailable'] and not m['menuOpen'] and not m['flipV'] for m in (current, history, target))
            vp = lambda m: np.array(m['rendererVP']).reshape(4, 4, order='F')
            # Validate the coordinate interpretation independently for every draw.
            for draw in record['draws']:
                cb = np.fromfile(geometry/f'sample-{sample}-draw{draw["draw"]}-vs-b12.bin', '<f4')
                assert np.max(abs(cb[64+16*eye:80+16*eye].reshape(4, 4)-vp(target))) < 1e-5
                assert np.max(abs(cb[320+4*eye:323+4*eye]-target['rendererPosAdjust'])) < .001
                assert np.max(abs(cb[328+4*eye:331+4*eye]-history['rendererPosAdjust'])) < .001
            name = f'sample-{sample}-eye-{eye}'
            dest = output/name
            dest.mkdir()
            shift = np.array(target['rendererPosAdjust'])-current['rendererPosAdjust']
            sw, sh = current['sourceWidth'], current['sourceHeight']
            assert (sw, sh) == (history['sourceWidth'], history['sourceHeight'])
            def depth_range(index):
                values=[tuple(float(n) for n in line.split('=')[1].replace(';',',').split(','))
                        for line in (geometry/f'sample-{index}.txt').read_text().splitlines() if '_viewports=' in line]
                assert len(values)==len(records['frames'][index-1]['draws'])
                assert all(v[0]==1 and v[-2:]==values[0][-2:] for v in values)
                return values[0][-2:]
            assert records['frames'][sample-2]['sequence']==history['controlSequence']
            params = struct.pack('<40f4I4f', *vp(current).ravel(), *vp(history).ravel(), *shift, 0,
                                 projection_infinity(current), projection_infinity(history), .002, int(np.ceil(min(sw,sh)*.02)),
                                 sw, sh, 1, 0, *depth_range(sample), *depth_range(sample-1))
            assert len(params) == 192
            (dest/'params.bin').write_bytes(params)
            (dest/'case.txt').write_text(f'sample={sample}\neye={eye}\nsequence={record["sequence"]}\n')
            inputs = []
            for label, path in [('current', sources[1-eye]), ('history', history_path)]:
                for plane in ('world', 'depth', 'player-mask'):
                    origin = path.parent/f'{plane}.afw'
                    os.link(origin, dest/f'{label}-{plane}.afw')
                    with origin.open('rb') as f:
                        digest = hashlib.file_digest(f, 'sha256').hexdigest()
                    inputs.append(dict(role=label, plane=plane, path=str(origin), sha256=digest))
            rows.append(dict(name=name, sample=sample, eye=eye, sequence=record['sequence'],
                             inputs=inputs, referenceMetadata=str(sources[eye]), historyMetadata=str(history_path)))
    (output/'manifest.json').write_text(json.dumps(dict(cases=rows, nativeTargetGPUInputs=0,
        pixelMaterialReplay=False, runtimeEligible=False, performanceRepresentative=False,
        selection=records.get('selection','full'),captureComplete=records.get('captureComplete',True),
        captureFailure=records.get('captureFailure')), indent=2)+'\n')
    print(f'Prepared {len(rows)} animated geometry cases; no native target textures.')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('geometry', 'audit', 'output'): p.add_argument(name, type=Path)
    a = p.parse_args()
    prepare(a.geometry, a.audit, a.output)
