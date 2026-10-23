"""Extend the installed eye contract to three audited indexed-draw families.

Only Common/VR and Effect/Water/Sky are overlaid. Grass owns b7 and is excluded;
object-instanced and indirect engine paths are not intercepted by this change.
"""
import argparse
import hashlib
import json
from pathlib import Path


def patch_vr(source):
    if 'AFW_GEOMETRY_FAMILY' in source or source.count('cbuffer AFWEngineEyeV1 : register(b7)') != 1:
        raise ValueError('Expected the installed V36 eye include')
    source = source.replace('// AFW engine single-eye V1: Lighting only; b7 is reserved by this contract.',
                            '// AFW engine single-eye: Lighting plus explicitly marked V45 families; scoped b7.')
    source = source.replace('#if defined(VR) && defined(LIGHTING)',
                            '#if defined(VR) && (defined(LIGHTING) || defined(AFW_GEOMETRY_FAMILY))')
    source = source.replace('cbuffer AFWEngineEyeV1 : register(b7)', '''#if AFW_GEOMETRY_FAMILY == 1
cbuffer AFWEffectEyeV1 : register(b7)
#elif AFW_GEOMETRY_FAMILY == 2
cbuffer AFWWaterEyeV1 : register(b7)
#elif AFW_GEOMETRY_FAMILY == 4
cbuffer AFWSkyEyeV1 : register(b7)
#else
cbuffer AFWEngineEyeV1 : register(b7)
#endif''')
    anchor = '#if defined(LIGHTING)\n        if (AFWEngineEyeActive()) placementStereo = 1.0f;'
    if source.count(anchor) != 1:
        raise ValueError('Unknown packed placement implementation')
    return source.replace(anchor, '#if defined(LIGHTING) || defined(AFW_GEOMETRY_FAMILY)\n        if (AFWEngineEyeActive()) placementStereo = 1.0f;')


def patch_family(source, family):
    if 'AFW_GEOMETRY_FAMILY' in source or 'register(b7)' in source:
        raise ValueError('Already patched or occupied b7')
    if family in (1, 4):
        anchor = 'uint eyeIndex = input.EyeIndex;'
        if source.count(anchor) != 1:
            raise ValueError('Unknown pixel eye forwarding')
        source = source.replace(anchor, 'uint eyeIndex = AFWEngineEyeActive() ? AFWEngineEyeControl.z : input.EyeIndex;')
        entry = 'PS_OUTPUT main(PS_INPUT input)\n{'
        if source.count(entry) != 1:
            raise ValueError('Unknown pixel entry')
        # Some Effect permutations never use eye-dependent lighting. Preserve
        # the two-stage contract in those variants with an explicit varying
        # agreement check; the selected VS produces exactly this eye index.
        source = source.replace(entry, entry + '''
#if defined(VR)
    if (AFWEngineEyeActive() && input.EyeIndex != AFWEngineEyeControl.z) discard;
#endif''')
    elif family != 2 or source.count('uint eyeIndex = Stereo::GetEyeIndexPS(input.HPosition, VPOSOffset);') != 1:
        raise ValueError('Unknown water pixel eye selection')
    return f'// AFW V45: scoped indexed geometry, native when b7 is inactive.\n#define AFW_GEOMETRY_FAMILY {family}\n' + source


def generate(installed, output):
    rows = []
    for name, family in [('Common/VR.hlsli', 0), ('Effect.hlsl', 1), ('Water.hlsl', 2), ('Sky.hlsl', 4)]:
        src = installed / name
        original = src.read_bytes()
        source = original.decode('utf-8-sig').replace('\r\n', '\n')
        patched = patch_vr(source) if not family else patch_family(source, family)
        native, target = output.parent / 'native' / name, output / name
        native.parent.mkdir(parents=True, exist_ok=True)
        target.parent.mkdir(parents=True, exist_ok=True)
        if native.exists() and native.read_bytes() != original:
            raise ValueError('Native source changed: ' + name)
        native.write_bytes(original)
        target.write_text(patched, encoding='utf-8')
        rows.append(dict(file=name, source=str(src), before=hashlib.sha256(original).hexdigest(),
                         after=hashlib.sha256(target.read_bytes()).hexdigest()))
    (output.parent / 'shader-overlay.json').write_text(json.dumps(rows, indent=2))
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('installed', type=Path)
    parser.add_argument('overlay', type=Path)
    args = parser.parse_args()
    print(json.dumps(generate(args.installed, args.overlay), indent=2))
