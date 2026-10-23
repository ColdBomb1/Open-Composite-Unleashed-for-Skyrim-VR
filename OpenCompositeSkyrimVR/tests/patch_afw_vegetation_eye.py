"""Add world-only grass/tree contracts in b9; preserve the stereo depth producer."""
import argparse
import hashlib
import json
from pathlib import Path


def patch(name, source):
    if 'AFWGrassEyeV1' in source or 'AFW_TREE_WORLD_V55' in source:
        raise ValueError('Already patched')
    if name == 'Common/VR.hlsli':
        anchor = '#elif AFW_GEOMETRY_FAMILY == 16\ncbuffer AFWDepthTreeEyeV1 : register(b7)'
        assert source.count(anchor) == 1
        return source.replace(anchor, anchor + '''
#elif AFW_GEOMETRY_FAMILY == 32
cbuffer AFWGrassEyeV1 : register(b9)
#elif AFW_GEOMETRY_FAMILY == 64
cbuffer AFWTreeEyeV1 : register(b9)''')
    if name == 'RunGrass.hlsl':
        assert 'AFW_GEOMETRY_FAMILY' not in source
        # Both PS variants use GetEyeIndexPS for lighting/motion, retaining the
        # reflected contract. Depth permutations never declare it.
        return '''// AFW V55: b9 selected-eye color; native b7/b8 fade data retained.
#if defined(VR) && !defined(RENDER_DEPTH) && !defined(TRUE_PBR)
#define AFW_GEOMETRY_FAMILY 32
#endif
''' + source
    assert name == 'DistantTree.hlsl'
    anchor = '#define AFW_GEOMETRY_FAMILY 16\n#endif'
    assert source.count(anchor) == 1
    return source.replace(anchor, '''#define AFW_GEOMETRY_FAMILY 16
#elif defined(VR)
// AFW_TREE_WORLD_V55: separate world contract, depth contract unchanged.
#define AFW_GEOMETRY_FAMILY 64
#endif''')


def generate(installed, output):
    rows = []
    for name in ('Common/VR.hlsli', 'RunGrass.hlsl', 'DistantTree.hlsl'):
        src = installed/name
        original = src.read_bytes()
        result = patch(name, original.decode('utf-8-sig').replace('\r\n', '\n'))
        native, target = output.parent/'native'/name, output/name
        native.parent.mkdir(parents=True, exist_ok=True)
        target.parent.mkdir(parents=True, exist_ok=True)
        if native.exists() and native.read_bytes() != original:
            raise ValueError('Native source changed: '+name)
        native.write_bytes(original)
        target.write_text(result, encoding='utf-8')
        rows.append(dict(file=name, source=str(src), before=hashlib.sha256(original).hexdigest(),
                         after=hashlib.sha256(target.read_bytes()).hexdigest()))
    (output.parent/'shader-overlay.json').write_text(json.dumps(rows, indent=2)+'\n')
    return rows


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('installed', type=Path)
    p.add_argument('overlay', type=Path)
    args = p.parse_args()
    print(json.dumps(generate(args.installed, args.overlay), indent=2))
