"""Add opt-in depth contracts to Utility and DistantTree, preserving other permutations."""
import argparse
import hashlib
import json
from pathlib import Path


def patch_vr(source):
    anchor = '#elif AFW_GEOMETRY_FAMILY == 4\ncbuffer AFWSkyEyeV1 : register(b7)'
    if source.count(anchor) != 1 or 'AFWDepthUtilityEyeV1' in source:
        raise ValueError('Expected V45 VR include')
    return source.replace(anchor, anchor + '''
#elif AFW_GEOMETRY_FAMILY == 8
cbuffer AFWDepthUtilityEyeV1 : register(b7)
#elif AFW_GEOMETRY_FAMILY == 16
cbuffer AFWDepthTreeEyeV1 : register(b7)''')


def patch_depth(source, family):
    if 'AFW_GEOMETRY_FAMILY' in source or 'register(b7)' in source:
        raise ValueError('Already patched or b7 occupied')
    condition = 'defined(VR) && defined(RENDER_DEPTH)'
    if family == 8:
        condition += ''' && !defined(RENDER_SHADOWMAP) && !defined(RENDER_SHADOWMAP_PB) && \\
    !defined(RENDER_SHADOWMASK) && !defined(RENDER_SHADOWMASKSPOT) && \\
    !defined(RENDER_SHADOWMASKPB) && !defined(RENDER_SHADOWMASKDPB) && \\
    !defined(STENCIL_ABOVE_WATER) && !defined(LOCALMAP_FOGOFWAR) && SHADOWFILTER != 2'''
    elif family != 16:
        raise ValueError('Unknown depth family')
    entry = 'PS_OUTPUT main(PS_INPUT input)\n{'
    if source.count(entry) != 1:
        raise ValueError('Unknown pixel entry')
    source = source.replace(entry, entry + '''
#if defined(AFW_GEOMETRY_FAMILY)
    // Retain a reflected PS contract even when the depth PS only alpha-tests.
    if (AFWEngineEyeActive() && input.EyeIndex != AFWEngineEyeControl.z) discard;
#endif''')
    return f'// AFW V54: selected-eye depth; other permutations remain native.\n#if {condition}\n#define AFW_GEOMETRY_FAMILY {family}\n#endif\n' + source


def generate(installed, output):
    rows = []
    for name, family in [('Common/VR.hlsli', 0), ('Utility.hlsl', 8), ('DistantTree.hlsl', 16)]:
        src = installed / name
        original = src.read_bytes()
        source = original.decode('utf-8-sig').replace('\r\n', '\n')
        result = patch_vr(source) if not family else patch_depth(source, family)
        native, target = output.parent / 'native' / name, output / name
        native.parent.mkdir(parents=True, exist_ok=True)
        target.parent.mkdir(parents=True, exist_ok=True)
        if native.exists() and native.read_bytes() != original:
            raise ValueError('Native source changed: ' + name)
        native.write_bytes(original)
        target.write_text(result, encoding='utf-8')
        rows.append(dict(file=name, source=str(src), before=hashlib.sha256(original).hexdigest(),
                         after=hashlib.sha256(target.read_bytes()).hexdigest()))
    (output.parent / 'shader-overlay.json').write_text(json.dumps(rows, indent=2))
    return rows


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('installed', type=Path)
    p.add_argument('overlay', type=Path)
    a = p.parse_args()
    print(json.dumps(generate(a.installed, a.overlay), indent=2))
