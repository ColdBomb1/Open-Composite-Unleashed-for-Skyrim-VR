"""Prepare the two-expression previous-wind fix without editing its source.

The installed Community Shaders Lighting VS computes previousInputPosition but
then ignores it for both rigid and skinned previous-world transformations.
Only the previous-frame input changes; current raster position is untouched.
"""
import argparse
import hashlib
import json
from pathlib import Path

REPLACEMENTS = (
    (b'mul(inputPosition, transpose(previousWorldMatrix))',
     b'mul(previousInputPosition, transpose(previousWorldMatrix))'),
    (b'mul(PreviousWorld[eyeIndex], inputPosition)',
     b'mul(PreviousWorld[eyeIndex], previousInputPosition)'),
)


def patch(source):
    if b'previousInputPosition.xyz += normal.xyz * treeShiftVector.y;' not in source:
        raise ValueError('Expected separate previous wind displacement was not found')
    result = source
    for before, after in REPLACEMENTS:
        if result.count(before) != 1 or result.count(after):
            raise ValueError('Unexpected or already-patched previous-world expression')
        result = result.replace(before, after)
    return result


def prepare(source, destination):
    if source.resolve() == destination.resolve():
        raise ValueError('Prepare a separate candidate; do not overwrite the source')
    original = source.read_bytes()
    result = patch(original)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.exists() and destination.read_bytes() != result:
        raise ValueError('Destination exists with different contents')
    destination.write_bytes(result)
    report = dict(source=str(source.resolve()), destination=str(destination.resolve()),
        sourceSHA256=hashlib.sha256(original).hexdigest(),
        candidateSHA256=hashlib.sha256(result).hexdigest(), changedExpressions=2)
    destination.with_suffix('.provenance.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('destination', type=Path)
    a = p.parse_args()
    prepare(a.source, a.destination)
