"""Write camera-only fixtures for the runtime frame planner; no target images."""
import argparse
import json
from pathlib import Path
import struct


def camera(m):
    floats = [*m['rendererView'], *m['rendererVP'], *m['rendererPreviousVP'],
              *m['rendererPosAdjust'], *m['rendererPreviousPosAdjust'],
              *m['renderFov'], *m['displayFov']]
    return struct.pack('<62f8I2Qq', *floats, *m['crop'], m['sourceWidth'], m['sourceHeight'],
                       m['eye'], m['controlSequence'], m['resourceGeneration'], 1, m['displayTime'])


def prepare(inputs, output):
    manifest = json.loads((inputs/'manifest.json').read_text())
    assert manifest['worldUISeparated'] and manifest['separatePlayerGeometry']
    output.mkdir(parents=True, exist_ok=False)
    for row in manifest['cases']:
        dest = output/row['name']
        dest.mkdir()
        for label, field in [('current', 'sourceMetadata'), ('target', 'targetMetadata'), ('history', 'historyMetadata')]:
            (dest/(label+'.bin')).write_bytes(camera(row[field]))
    (output/'provenance.json').write_text(json.dumps(dict(
        inputManifest=str((inputs/'manifest.json').resolve()),
        sceneEpoch=1, sceneEpochScope='test fixture only; live caller must invalidate on load/reset',
        targetCameraOnly=True, targetImages=False), indent=2)+'\n')
    print(f'Prepared {len(manifest["cases"])} camera-only frame cases.')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('inputs', type=Path)
    p.add_argument('output', type=Path)
    args = p.parse_args()
    prepare(args.inputs, args.output)
