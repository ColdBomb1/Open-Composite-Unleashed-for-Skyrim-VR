"""Inventory direct-selector coverage in an existing capture; never authorize suppression."""
import argparse
from collections import Counter
import json
from pathlib import Path

from afw_direct_stereo_prepare import read, sha, write


def inventory(programs, capture, width, height):
    manifest = read(programs)
    if not manifest['passed'] or manifest['kind'] != 'native_coordinate_direct_selectors':
        raise ValueError('Wrong shader domain')
    known = {p['original']['sha256'] for p in manifest['programs']}
    states = {}
    counts = Counter()
    missing = Counter()
    frames = set()
    with capture.open() as stream:
        for line in stream:
            row = json.loads(line)
            if row.get('event') == 'state':
                # Keep only immutable fields used by this inventory.
                states[row['id']] = {k: row.get(k) for k in ('vs', 'cs', 'gs', 'hs', 'ds', 'viewports', 'inputAssembler')}
            elif row.get('event') == 'command' and row.get('phase') == 3:
                frames.add(row['frame'])
                counts['worldCommands'] += 1
                state = states[row['state']]
                if row.get('kind') == 'Dispatch':
                    digest = (state['cs'] or {}).get('sha256')
                    counts['knownComputeCommands' if digest in known else 'otherComputeCommands'] += 1
                    continue
                if row.get('kind') not in (2, 3) or row.get('instances', 0) < 2 or row['instances'] % 2:
                    counts['otherDrawShapes'] += 1
                    continue
                vp = state['viewports'] or []
                if len(vp) != 1 or vp[0][:4] != [0, 0, width, height]:
                    counts['otherViewports'] += 1
                    continue
                if state['gs'] or state['hs'] or state['ds']:
                    counts['extraGeometryStages'] += 1
                    continue
                ia = state['inputAssembler'] or {}
                if not ia.get('layoutAvailable') or any(e.get('step', 0) % 2 for e in ia.get('elements', [])):
                    counts['unreviewedLayouts'] += 1
                    continue
                digest = (state['vs'] or {}).get('sha256')
                if digest in known:
                    counts['knownStereoDrawShapes'] += 1
                    counts['knownStereoInstances'] += row['instances']
                else:
                    counts['missingStereoDrawShapes'] += 1
                    missing[str(digest)] += 1
    return dict(programManifestSHA256=sha(programs), capture=str(capture), captureSHA256=sha(capture),
                worldFrames=sorted(frames), dimensions=[width, height], counts=dict(counts),
                missingVertexPrograms=dict(missing), suppressionAuthorized=False,
                liveTargetQueryAndDependencyAdmissionRequired=True, performanceMeasured=False)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('programs', type=Path)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--width', type=int, required=True)
    parser.add_argument('--height', type=int, required=True)
    args = parser.parse_args()
    result = inventory(args.programs, args.capture, args.width, args.height)
    write(args.output, result)
    print(json.dumps(result, indent=2))
